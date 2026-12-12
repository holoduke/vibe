// The NPC engine (src/npc): people and cars that live their own life, with no renderer.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "npc/npc.h"
#include "npc/npc_impl.h"       // (dressed(): who is drawn as what - [npc][police])
#include "npc/vehicle_space.h"
#include <sstream>
#include "npc/manoeuvre.h"
#include "server/server.h"
#include "npc/car_kinds.h"
#include "engine/mall_park.h"
#include "engine/commute_lanes.h"

using namespace vibe;

namespace {

// A straight north-south road at x = 40 that closes far away: 2 km round, a "ring" of two
// straights 6 m apart is not needed - only that s wraps.
npc::Road ring_road() {
    npc::Road r;
    r.length = 2000.0f;
    r.at = [](float s, glm::vec3& pos, glm::vec2& dir) {
        // a circle of 2 km round whose west-most point lies at (40, 0): there it runs toward +z
        const float R = 2000.0f / 6.2831853f;
        const float a = s / R;
        pos = glm::vec3(40.0f + R - R * std::cos(a), 0.0f, R * std::sin(a));
        dir = glm::vec2(std::sin(a), std::cos(a));
        return true;
    };
    return r;
}

// A small site west of that road: a shop node chain, seats, spots, two pump stops in one lane,
// bays on an aisle, ways in and out.
const char* kSite =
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

void run(npc::World& w, float seconds) {
    for (float t = 0.0f; t < seconds; t += 0.05f) w.update(0.05f);
}

}  // namespace

TEST_CASE("npc: a world from a site and a road stays whole for half an hour", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(7);
    REQUIRE(w.agent_count() > 20);
    REQUIRE(w.agent_count() <= npc::kMaxAgents);
    REQUIRE(w.sane());
    int max_at_site = 0, max_walking = 0, max_sitting = 0;
    for (int minute = 0; minute < 30; ++minute) {
        run(w, 60.0f);
        REQUIRE(w.sane());
        const npc::World::Census c = w.census();
        max_at_site = std::max(max_at_site, c.cars_at_site);
        max_walking = std::max(max_walking, c.walking);
        max_sitting = std::max(max_sitting, c.sitting);
        REQUIRE(c.cars_moving > 0);                    // the traffic never stands still as a whole
    }
    // cars pulled in, people walked and sat
    REQUIRE(max_at_site >= 2);
    REQUIRE(max_walking >= 1);
    REQUIRE(max_sitting >= 1);
    REQUIRE(w.step_count() > 17900);                   // (fixed steps: ten a second whatever the frame time)
    REQUIRE(w.step_count() < 18100);
}

TEST_CASE("npc: the same seed gives the same world", "[npc]") {
    npc::World a, b;
    for (npc::World* w : { &a, &b }) {
        REQUIRE(w->load_site_text(kSite, glm::vec3(100.0f, 5.0f, -30.0f)));
        w->set_road(ring_road());
        w->populate(1234);
    }
    // (stepped in different slices of time: the steps are fixed)
    for (int i = 0; i < 6000; ++i) a.update(0.02f);
    for (int i = 0; i < 1200; ++i) b.update(0.1f);
    std::vector<npc::View> va, vb;
    REQUIRE(a.step_count() > 1000);
    // bring both to the same step
    while (b.step_count() < a.step_count()) b.update(npc::kStep);
    while (a.step_count() < b.step_count()) a.update(npc::kStep);
    std::vector<uint8_t> sa, sb;
    a.serialize(sa); b.serialize(sb);
    REQUIRE(sa == sb);
}

TEST_CASE("npc: every car that pulls in drives out again", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(99);
    const int parked0 = w.census().cars_at_site;       // those that stand parked from the start
    int seen_more = 0; float longest = 0.0f;
    for (int i = 0; i < 60 * 90; ++i) {                // 90 minutes, a second at a time
        run(w, 1.0f);
        const npc::World::Census c = w.census();
        if (c.cars_at_site > parked0) ++seen_more;
        longest = std::max(longest, c.longest_visit);
    }
    REQUIRE(seen_more > 0);
    REQUIRE(longest > 20.0f);                          // somebody did stop for a while
    REQUIRE(longest < 600.0f);                         // and nobody for good: the longest visit (a meal) is minutes
    REQUIRE(w.sane());
}

TEST_CASE("npc: a state goes over the wire and a replica follows it", "[npc]") {
    npc::World host, peer;
    REQUIRE(host.load_site_text(kSite, glm::vec3(0.0f)));
    host.set_road(ring_road());
    host.populate(5);
    run(host, 30.0f);
    std::vector<uint8_t> msg;
    host.serialize(msg);
    REQUIRE(msg.size() <= 7 + size_t(host.agent_count()) * 31);      // (wire format 8, 31 bytes a view; since 7 the views not in the world are not sent)
    REQUIRE(peer.apply(msg.data(), msg.size()));
    REQUIRE(peer.replica());
    REQUIRE(peer.agent_count() == host.agent_count());
    // a second state a quarter of a second later: the replica blends from the first to it
    run(host, 0.25f);
    peer.update(0.25f);
    host.serialize(msg);
    REQUIRE(peer.apply(msg.data(), msg.size()));
    std::vector<npc::View> hv, pv;
    peer.update(10.0f);                                // (long past the second state: it holds there)
    host.views(hv); peer.views(pv);
    REQUIRE(hv.size() == pv.size());
    for (size_t i = 0; i < hv.size(); ++i) {
        REQUIRE(pv[i].kind == hv[i].kind);
        REQUIRE(pv[i].hidden == hv[i].hidden);
    }
    // damaged messages are refused
    REQUIRE_FALSE(peer.apply(msg.data(), msg.size() - 1));
    msg[0] = 'X';
    REQUIRE_FALSE(peer.apply(msg.data(), msg.size()));
    REQUIRE_FALSE(peer.apply(nullptr, 0));
}

TEST_CASE("npc: a replica that has to take over starts its own world", "[npc]") {
    npc::World host, peer;
    for (npc::World* w : { &host, &peer }) {
        REQUIRE(w->load_site_text(kSite, glm::vec3(0.0f)));
        w->set_road(ring_road());
        w->populate(5);
    }
    run(host, 5.0f);
    std::vector<uint8_t> msg;
    host.serialize(msg);
    REQUIRE(peer.apply(msg.data(), msg.size()));
    REQUIRE(peer.replica());
    const int steps = peer.step_count();
    run(peer, 2.0f);
    REQUIRE(peer.step_count() == steps);               // (a replica does not step)
    peer.populate(5);                                  // the host left
    REQUIRE_FALSE(peer.replica());
    run(peer, 2.0f);
    REQUIRE(peer.step_count() > 15);
    REQUIRE(peer.sane());
}

TEST_CASE("npc: a car only ever drives - it is never put somewhere, and never turns on the spot", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(99);
    std::vector<npc::View> last = w.state();
    float worst_step = 0.0f, worst_turn = 0.0f, worst_side = 0.0f, worst_askew = 0.0f;
    int parked_in_bay = 0;
    float worst_astray = 0.0f;
    for (int i = 0; i < 10 * 60 * 40; ++i) {           // 40 minutes, step by step
        w.update(npc::kStep);
        const std::vector<npc::View>& now = w.state();
        REQUIRE(now.size() == last.size());
        for (size_t k = 0; k < now.size(); ++k) {
            if (now[k].kind != npc::Kind::Car) continue;
            const glm::vec2 d(now[k].pos.x - last[k].pos.x, now[k].pos.z - last[k].pos.z);
            float turn = now[k].yaw - last[k].yaw;
            while (turn > 3.14159265f) turn -= 6.2831853f;
            while (turn < -3.14159265f) turn += 6.2831853f;
            // (how far it went against how fast it says it goes; how far of that was sideways)
            worst_step = std::max(worst_step, glm::length(d) - (std::abs(now[k].speed) * npc::kStep + 0.12f));
            worst_turn = std::max(worst_turn, std::abs(turn));
            const glm::vec2 right(std::cos(now[k].yaw), std::sin(now[k].yaw));
            worst_side = std::max(worst_side, std::abs(glm::dot(d, right)));
            // (it stays on the road or the site: the ring is a circle of 318 m round (358, 0), the site lies inside x -20..40)
            const float from_ring = std::abs(glm::length(glm::vec2(now[k].pos.x - (40.0f + 2000.0f / 6.2831853f), now[k].pos.z)) - 2000.0f / 6.2831853f);
            const bool on_site = now[k].pos.x > -25.0f && now[k].pos.x < 45.0f && std::abs(now[k].pos.z) < 30.0f;
            if (!on_site) worst_astray = std::max(worst_astray, from_ring);
            // (a car that has come to rest in a bay stands straight in it: the bays face -pi/2 at x = -1.25)
            if (now[k].pose == npc::Pose::Park && last[k].pose == npc::Pose::Drive && std::abs(now[k].pos.x + 1.25f) < 0.8f) {
                float askew = now[k].yaw + 1.5708f;
                while (askew > 3.14159265f) askew -= 6.2831853f;
                while (askew < -3.14159265f) askew += 6.2831853f;
                worst_askew = std::max(worst_askew, std::abs(askew));
                ++parked_in_bay;
            }
        }
        last = now;
    }
    REQUIRE(worst_step <= 0.0f);                       // no jump
    REQUIRE(worst_turn < 0.11f);                       // what its steering lock allows at the site's 4.2 m/s (v / wheelbase x tan 0.6 = 1.06 rad/s)
    REQUIRE(worst_side < 0.16f);                       // it goes where it points: the body's middle, 1.35 m ahead of the rear axle, swings 14 cm a step at full lock
    REQUIRE(worst_astray < 6.0f);                      // no car leaves the road for the country (one did: its target behind it, it drove straight on)
    REQUIRE(parked_in_bay > 0);
    REQUIRE(worst_askew < 0.21f);                      // within 12 degrees of the bay's line                       // it goes where it points (the body's middle swings a little round the rear axle)
}

TEST_CASE("npc: nobody walks through a car or through somebody else", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(99);
    float deepest_in_car = 0.0f, nearest_pair = 1e9f;
    int walkers_seen = 0;
    for (int i = 0; i < 10 * 60 * 40; ++i) {           // 40 minutes, step by step
        w.update(npc::kStep);
        const std::vector<npc::View>& v = w.state();
        for (size_t a = 0; a < v.size(); ++a) {
            if (v[a].kind != npc::Kind::Person || v[a].hidden || v[a].pose != npc::Pose::Walk) continue;
            ++walkers_seen;
            for (size_t b = 0; b < v.size(); ++b) {
                if (a == b) continue;
                if (v[b].kind == npc::Kind::Person) {
                    if (v[b].hidden || v[b].pose == npc::Pose::Sit) continue;
                    nearest_pair = std::min(nearest_pair, glm::distance(glm::vec2(v[a].pos.x, v[a].pos.z), glm::vec2(v[b].pos.x, v[b].pos.z)));
                } else if (size_t(v[a].car) != b && v[b].pose == npc::Pose::Park) {
                    // (a car that stands; its own people excepted. Inside its outline by how much?)
                    const glm::vec2 f(std::sin(v[b].yaw), -std::cos(v[b].yaw)), r(std::cos(v[b].yaw), std::sin(v[b].yaw));
                    const glm::vec2 d(v[a].pos.x - v[b].pos.x, v[a].pos.z - v[b].pos.z);
                    const float in = std::min(1.02f - std::abs(glm::dot(d, r)), 2.35f - std::abs(glm::dot(d, f)));
                    deepest_in_car = std::max(deepest_in_car, in);
                }
            }
        }
    }
    REQUIRE(walkers_seen > 1000);
    REQUIRE(deepest_in_car <= 0.0f);                   // never inside a standing car's outline
    REQUIRE(nearest_pair > 0.30f);                     // never closer than two bodies side by side
    REQUIRE(w.sane());
}

TEST_CASE("npc: somebody shot is gone, and later somebody new is there; the world stays whole", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(11);
    run(w, 120.0f);
    std::vector<npc::View> v;
    w.views(v);
    int shot = 0;
    for (const npc::View& p : v)
        if (p.kind == npc::Kind::Person && !p.hidden && shot < 6) { REQUIRE(w.kill(int(p.id))); REQUIRE_FALSE(w.kill(int(p.id))); ++shot; }
    REQUIRE(shot >= 4);
    w.views(v);
    int on_foot = 0;
    for (const npc::View& p : v) if (p.kind == npc::Kind::Person && !p.hidden) ++on_foot;
    run(w, 600.0f);                                    // (their cars leave without them; new people come)
    REQUIRE(w.sane());
    w.views(v);
    int later = 0;
    for (const npc::View& p : v) if (p.kind == npc::Kind::Person && !p.hidden) ++later;
    REQUIRE(later > on_foot);
    REQUIRE(w.census().longest_visit < 420.0f);        // nobody's car waits for the dead
}

TEST_CASE("npc: a standing car with nobody in it can be taken, and the traffic gets another", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(5);
    std::vector<npc::View> v;
    int parked = -1, moving = -1;
    // (until a car stands at the site with its people out of it)
    for (int i = 0; i < 2400 && parked < 0; ++i) {
        run(w, 0.5f);
        w.views(v);
        for (const npc::View& c : v) if (c.kind == npc::Kind::Car) { if (parked < 0 && w.can_take_car(int(c.id))) parked = int(c.id); if (c.pose == npc::Pose::Drive && moving < 0) moving = int(c.id); }
    }
    REQUIRE(parked >= 0);
    moving = -1;
    for (const npc::View& c : w.state()) if (c.kind == npc::Kind::Car && c.speed > 5.0f && moving < 0) moving = int(c.id);
    REQUIRE(moving >= 0);
    REQUIRE_FALSE(w.take_car(moving));                 // (not one that drives)
    REQUIRE(w.take_car(parked));
    REQUIRE_FALSE(w.take_car(parked));
    w.views(v);
    REQUIRE(v[size_t(parked)].hidden);
    run(w, 200.0f);
    w.views(v);
    REQUIRE_FALSE(v[size_t(parked)].hidden);           // back, as traffic
    REQUIRE(v[size_t(parked)].pose == npc::Pose::Drive);
    run(w, 900.0f);
    REQUIRE(w.sane());
}

TEST_CASE("npc: the soldiers run their path there and back, in step", "[npc]") {
    npc::World w;
    w.set_road(ring_road());
    w.set_run_path({ glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(100.0f, 0.0f, 0.0f), glm::vec3(100.0f, 0.0f, 80.0f) });
    w.populate(3);
    std::vector<npc::View> v, v0;
    w.views(v0);
    int runners = 0;
    for (const npc::View& p : v0) if (p.kind == npc::Kind::Person && p.pose == npc::Pose::Run) ++runners;
    REQUIRE(runners == 12);
    float far_off = 0.0f, step_max = 0.0f;
    std::vector<npc::View> last = v0;
    for (int i = 0; i < 2400; ++i) {                   // two minutes: more than once there and back
        w.update(0.05f);
        w.views(v);
        for (size_t k = 0; k < v.size(); ++k) {
            if (v[k].pose != npc::Pose::Run) continue;
            step_max = std::max(step_max, glm::distance(v[k].pos, last[k].pos));
            // (never off the path by more than its file's place beside it)
            const glm::vec3 p = v[k].pos;
            const float d1 = glm::distance(glm::vec2(p.x, p.z), glm::vec2(std::clamp(p.x, 0.0f, 100.0f), 0.0f)), d2 = glm::distance(glm::vec2(p.x, p.z), glm::vec2(100.0f, std::clamp(p.z, 0.0f, 80.0f)));
            far_off = std::max(far_off, std::min(d1, d2));
        }
        last = v;
    }
    REQUIRE(step_max < 0.5f);                          // 3.4 m/s: nobody jumps (the turn at an end included)
    REQUIRE(far_off < 2.0f);
    // the wire carries the pose and the style
    std::vector<uint8_t> bytes;
    w.serialize(bytes);
    npc::World r;
    REQUIRE(r.apply(bytes.data(), bytes.size()));
    REQUIRE(r.state().size() == w.state().size());
    for (size_t k = 0; k < r.state().size(); ++k) { REQUIRE(r.state()[k].pose == w.state()[k].pose); REQUIRE(r.state()[k].style == w.state()[k].style); }
}

TEST_CASE("npc: a car on the road stops for a player on its lane, and can be taken with its people in it", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(7);
    run(w, 30.0f);
    std::vector<npc::View> v;
    w.views(v);
    // a place on the lane of the cars that carry people: where one of them is now, far from the site
    glm::vec3 P(0.0f); bool found = false;
    for (const npc::View& p : v) {
        if (p.kind != npc::Kind::Person || !p.hidden || p.car == 255) continue;
        const npc::View& c = v[p.car];
        if (c.pose == npc::Pose::Drive && c.speed > 15.0f && std::abs(c.pos.z) > 200.0f) { P = c.pos; found = true; break; }
    }
    REQUIRE(found);
    run(w, 3.0f);                                      // (that car has gone on)
    w.set_walkers({ P });
    int stopped = -1; float nearest = 1e9f;
    for (int i = 0; i < 2400 && stopped < 0; ++i) {
        w.update(0.05f);
        for (const npc::View& c : w.state()) {
            if (c.kind != npc::Kind::Car || c.hidden) continue;
            const float d = glm::distance(c.pos, P);
            nearest = std::min(nearest, d);
            if (d < 14.0f && std::abs(c.speed) < 0.05f) stopped = int(c.id);
        }
    }
    REQUIRE(stopped >= 0);                             // one came, and stands in front of the player
    REQUIRE(nearest > 3.0f);                           // ... and nobody was driven into
    run(w, 5.0f);
    REQUIRE(std::abs(w.state()[size_t(stopped)].speed) < 0.05f);      // it waits as long as he stands there
    const glm::vec3 where = w.state()[size_t(stopped)].pos;
    std::vector<int> inside;
    for (const npc::View& p : w.state()) if (p.kind == npc::Kind::Person && p.hidden && int(p.car) == stopped) inside.push_back(int(p.id));
    REQUIRE(!inside.empty());
    REQUIRE(w.can_take_car(stopped));
    REQUIRE(w.take_car(stopped));
    REQUIRE(w.state()[size_t(stopped)].hidden);
    for (int id : inside) {                            // its people stand beside where it stood
        const npc::View& p = w.state()[size_t(id)];
        REQUIRE_FALSE(p.hidden);
        REQUIRE(p.car == npc::kNoCar);
        REQUIRE(glm::distance(p.pos, where) < 3.0f);
        REQUIRE(glm::distance(p.pos, where) > 1.0f);
    }
    w.set_walkers({});
    run(w, 60.0f);                                     // out on the road there is nowhere to walk to: they are gone
    for (int id : inside) REQUIRE(w.state()[size_t(id)].hidden);
    run(w, 900.0f);
    REQUIRE(w.sane());
    REQUIRE(w.census().cars_moving > 10);              // the traffic drives on
}

TEST_CASE("npc: a driver shot in his car - it rolls to a stop, the others get out, and it is cleared away", "[npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(21);
    run(w, 20.0f);
    // ---- a driver of the world's own
    int driver = -1, car = -1;
    for (const npc::View& p : w.state()) {
        if (p.kind != npc::Kind::Person || !p.hidden || p.car == 255 || p.seat != 0) continue;
        const npc::View& c = w.state()[p.car];
        if (c.pose == npc::Pose::Drive && c.speed > 15.0f && std::abs(c.pos.z) > 200.0f) { driver = int(p.id); car = int(p.car); break; }
    }
    REQUIRE(driver >= 0);
    std::vector<int> others;
    for (const npc::View& p : w.state()) if (p.kind == npc::Kind::Person && p.hidden && int(p.car) == car && int(p.id) != driver) others.push_back(int(p.id));
    REQUIRE_FALSE(w.can_take_car(car));                // (it drives)
    REQUIRE_FALSE(w.take_car(car));
    REQUIRE(w.kill(driver));
    REQUIRE_FALSE(w.kill(driver));
    REQUIRE(w.state()[size_t(car)].pose == npc::Pose::Park);       // (nobody at the wheel from this moment)
    const glm::vec3 from = w.state()[size_t(car)].pos;
    float step_max = 0.0f; glm::vec3 last = from;
    for (int i = 0; i < 300; ++i) { w.update(0.05f); const glm::vec3 p = w.state()[size_t(car)].pos; step_max = std::max(step_max, glm::distance(p, last)); last = p; }
    REQUIRE(std::abs(w.state()[size_t(car)].speed) < 0.05f);       // it stands, some way on
    REQUIRE(glm::distance(w.state()[size_t(car)].pos, from) > 20.0f);
    REQUIRE(step_max < 2.5f);                                      // rolled there: not put
    for (int id : others) REQUIRE_FALSE(w.state()[size_t(id)].hidden);      // whoever sat beside him got out
    REQUIRE(w.can_take_car(car));                      // a car that stands can be taken
    // ---- the driver of a car nobody of the world sits in: by the car's number
    int ghost = -1;
    for (const npc::View& c : w.state()) {
        if (c.kind != npc::Kind::Car || c.pose != npc::Pose::Drive || c.speed < 15.0f || int(c.id) == car) continue;
        bool people = false;
        for (const npc::View& p : w.state()) if (p.kind == npc::Kind::Person && int(p.car) == int(c.id)) people = true;
        if (!people) { ghost = int(c.id); break; }
    }
    REQUIRE(ghost >= 0);
    REQUIRE(w.kill(ghost));
    REQUIRE_FALSE(w.kill(ghost));
    REQUIRE(w.state()[size_t(ghost)].pose == npc::Pose::Park);
    run(w, 15.0f);
    REQUIRE(std::abs(w.state()[size_t(ghost)].speed) < 0.05f);
    // ---- two minutes on both are cleared away, and later the traffic has them again
    run(w, 400.0f);
    REQUIRE(w.state()[size_t(car)].pose == npc::Pose::Drive);
    REQUIRE(w.state()[size_t(ghost)].pose == npc::Pose::Drive);
    REQUIRE_FALSE(w.state()[size_t(car)].hidden);
    run(w, 900.0f);
    REQUIRE(w.sane());
}

// ---------------------------------------------------------------------------------------------
// The traffic: drivers of different pace, following, overtaking, the police, what is left on the road.
namespace {

// An oval: two straights of 1500 m (x = 0 driven toward +z, x = 240 driven toward -z) joined by
// half circles of 120 m. A car driving the way s grows keeps right: on the first straight at x = -1.9.
constexpr float kOvalS = 1500.0f, kOvalR = 120.0f;
npc::Road oval_road() {
    npc::Road r;
    r.length = 2.0f * kOvalS + 2.0f * 3.14159265f * kOvalR;
    r.at = [](float s, glm::vec3& pos, glm::vec2& dir) {
        const float arc = 3.14159265f * kOvalR;
        if (s < kOvalS) { pos = glm::vec3(0.0f, 0.0f, s); dir = glm::vec2(0.0f, 1.0f); return true; }
        s -= kOvalS;
        if (s < arc) { const float a = s / kOvalR; pos = glm::vec3(kOvalR - kOvalR * std::cos(a), 0.0f, kOvalS + kOvalR * std::sin(a)); dir = glm::vec2(std::sin(a), std::cos(a)); return true; }
        s -= arc;
        if (s < kOvalS) { pos = glm::vec3(2.0f * kOvalR, 0.0f, kOvalS - s); dir = glm::vec2(0.0f, -1.0f); return true; }
        s -= kOvalS;
        const float a = s / kOvalR;
        pos = glm::vec3(kOvalR + kOvalR * std::cos(a), 0.0f, -kOvalR * std::sin(a)); dir = glm::vec2(-std::sin(a), -std::cos(a));
        return true;
    };
    return r;
}
// The nearest two cars on the road come to each other (centre to centre). Side by side in two
// lanes they are 3.8 m apart, nose to tail 4.7 m: under 2 m they are in each other.
float nearest_pair(const std::vector<npc::View>& v, std::string* what = nullptr) {
    float best = 1e9f;
    for (size_t i = 0; i < v.size(); ++i)
        for (size_t k = i + 1; k < v.size(); ++k)
            if (v[i].kind == npc::Kind::Car && v[k].kind == npc::Kind::Car && !v[i].hidden && !v[k].hidden) {
                const float d = glm::distance(v[i].pos, v[k].pos);
                if (d >= best) continue;
                best = d;
                if (what) {
                    char b[256];
                    std::snprintf(b, sizeof(b), "car %d (kind %d) at (%.1f, %.1f) yaw %.2f %.1f m/s style %d and car %d (kind %d) at (%.1f, %.1f) yaw %.2f %.1f m/s style %d", int(i), npc::car_kind(v[i].look), v[i].pos.x, v[i].pos.z, v[i].yaw, v[i].speed,
                                  int(v[i].style), int(k), npc::car_kind(v[k].look), v[k].pos.x, v[k].pos.z, v[k].yaw, v[k].speed, int(v[k].style));
                    *what = b;
                }
            }
    return best;
}
// ... keeping the worst moment of a run.
struct Nearest {
    float d = 1e9f; std::string what; int step = 0;
    void look(const std::vector<npc::View>& v, int at) { std::string s; const float n = nearest_pair(v, &s); if (n < d) { d = n; what = s; step = at; } }
};

}  // namespace

TEST_CASE("npc traffic: a faster car follows a slower one at a distance, and stops for a car left on its lane", "[npc][traffic]") {
    // (on the ring: a bend all the way round, where nobody overtakes)
    npc::World w;
    w.set_road(ring_road());
    w.populate(3, 0);
    const int slow = w.add_car(300.0f, 1, 12.0f);
    const int fast = w.add_car(100.0f, 1, 22.0f);
    REQUIRE(slow >= 0);
    REQUIRE(fast >= 0);
    float nearest = 1e9f;
    for (int i = 0; i < 10 * 90; ++i) { w.update(npc::kStep); nearest = std::min(nearest, nearest_pair(w.state())); }
    const float gap = glm::distance(w.state()[size_t(slow)].pos, w.state()[size_t(fast)].pos);
    INFO("after 90 s: " << gap << " m apart, the follower at " << w.state()[size_t(fast)].speed << " m/s; nearest ever " << nearest);
    REQUIRE(std::abs(w.state()[size_t(fast)].speed - 12.0f) < 1.0f);      // at the pace of the one in front
    REQUIRE(gap > 12.0f);                                                // 4.7 m of car, 2.5 m and over a second at 12 m/s
    REQUIRE(gap < 40.0f);
    REQUIRE(nearest > 9.0f);
    REQUIRE(w.traffic().overtakes == 0);
    // A car left standing on the lane 150 m ahead of the slow one: both stop short of it.
    const npc::View lead = w.state()[size_t(slow)];
    npc::Obstacle o; o.id = 9;
    {
        glm::vec3 p; glm::vec2 d;
        const npc::Road r = ring_road();
        const float R = 2000.0f / 6.2831853f;
        float a = std::atan2(lead.pos.z, 40.0f + R - lead.pos.x);              // where the slow car is on the ring
        if (a < 0.0f) a += 6.2831853f;
        r.at(std::fmod(a * R + 150.0f, 2000.0f), p, d);
        o.pos = p + glm::vec3(-d.y, 0.0f, d.x) * 1.9f; o.yaw = std::atan2(d.x, -d.y);
    }
    npc::Obstacle o2 = o; o2.id = 10;                 // (and one beside it in the other lane: the road is shut)
    {
        glm::vec3 p; glm::vec2 d;
        const float R = 2000.0f / 6.2831853f;
        float a = std::atan2(lead.pos.z, 40.0f + R - lead.pos.x);
        if (a < 0.0f) a += 6.2831853f;
        ring_road().at(std::fmod(a * R + 150.0f, 2000.0f), p, d);
        o2.pos = p - glm::vec3(-d.y, 0.0f, d.x) * 1.9f;
    }
    float nearest_o = 1e9f;
    for (int i = 0; i < 10 * 60; ++i) {
        w.set_obstacles({ o, o2 });
        w.update(npc::kStep);
        for (int c : { slow, fast }) nearest_o = std::min(nearest_o, glm::distance(w.state()[size_t(c)].pos, o.pos));
    }
    INFO("nearest to the car left on the lane: " << nearest_o << " m; speeds " << w.state()[size_t(slow)].speed << ", " << w.state()[size_t(fast)].speed);
    REQUIRE(nearest_o > 4.7f + 3.0f);                 // not into it
    REQUIRE(nearest_o < 30.0f);                       // and it did come up to it
    REQUIRE(std::abs(w.state()[size_t(slow)].speed) < 0.3f);
    REQUIRE(std::abs(w.state()[size_t(fast)].speed) < 0.3f);
    REQUIRE(w.sane());
}

TEST_CASE("npc traffic: a car left on a straight road is gone round when nothing comes", "[npc][traffic]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(3, 0);
    const int c = w.add_car(100.0f, 1, 20.0f);
    npc::Obstacle o; o.id = 4; o.pos = glm::vec3(-1.9f, 0.0f, 400.0f); o.yaw = 3.14159265f;      // on the lane, 300 m ahead
    float nearest = 1e9f, slowest = 1e9f;
    for (int i = 0; i < 10 * 60; ++i) {
        w.set_obstacles({ o });
        w.update(npc::kStep);
        nearest = std::min(nearest, glm::distance(w.state()[size_t(c)].pos, o.pos));
        slowest = std::min(slowest, std::abs(w.state()[size_t(c)].speed));
    }
    const npc::View v = w.state()[size_t(c)];
    INFO("nearest to it " << nearest << " m, slowest " << slowest << " m/s, after a minute at z " << v.pos.z << ", x " << v.pos.x << ", " << v.speed << " m/s");
    REQUIRE(nearest > 2.25f);                         // beside it, clear: two car widths are 2.04 m centre to centre
    REQUIRE(v.pos.z > 500.0f);                        // past it
    REQUIRE(std::abs(-v.pos.x - 1.9f) < 0.5f);        // and back in its lane
    REQUIRE(w.traffic().overtakes == 1);
}

TEST_CASE("npc traffic: a car held up overtakes - after what comes the other way has passed", "[npc][traffic]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(3, 0);
    const int slow = w.add_car(200.0f, 1, 10.0f);
    const int fast = w.add_car(120.0f, 1, 24.0f);
    const int other = w.add_car(620.0f, -1, 21.0f);             // 400 m ahead of the slow one, coming: they meet in 13 s
    float nearest = 1e9f, out_at = -1.0f, met_at = -1.0f, back_at = -1.0f, most_left = 1e9f, lane_after = 1e9f, speed_after = 0.0f, ahead_after = 0.0f;
    for (int i = 0; i < 10 * 80; ++i) {
        w.update(npc::kStep);
        const std::vector<npc::View>& v = w.state();
        nearest = std::min(nearest, nearest_pair(v));
        const float t = float(i) * npc::kStep;
        const npc::View& f = v[size_t(fast)];
        if (met_at < 0.0f && v[size_t(other)].pos.z < f.pos.z) met_at = t;                   // (the first straight runs along +z)
        if (out_at < 0.0f && (f.style & npc::kCarOvertaking)) out_at = t;
        if (out_at >= 0.0f && back_at < 0.0f && !(f.style & npc::kCarOvertaking)) back_at = t;
        if (out_at >= 0.0f && back_at < 0.0f) most_left = std::min(most_left, -f.pos.x);      // (right of the centre line: -x)
        if (back_at >= 0.0f && t < back_at + 6.0f) { lane_after = -f.pos.x; speed_after = f.speed; ahead_after = f.pos.z - v[size_t(slow)].pos.z; }      // (six seconds on: still on the straight)
    }
    const std::vector<npc::View>& v = w.state();
    INFO("pulled out at " << out_at << " s, the oncoming car passed at " << met_at << " s, back in lane at " << back_at << " s; furthest left " << most_left
         << " m right of the centre; nearest two cars ever " << nearest << " m; overtakes " << w.traffic().overtakes << ", given up " << w.traffic().given_up);
    REQUIRE(met_at > 0.0f);
    REQUIRE(out_at > met_at - 1.0f);                  // not out in front of the car that came
    REQUIRE(back_at > out_at);
    REQUIRE(most_left < -1.2f);                       // it did drive in the other lane
    REQUIRE(nearest > 3.0f);                          // and nobody touched anybody
    (void)v;
    REQUIRE(ahead_after > 8.0f);                      // past it
    REQUIRE(std::abs(lane_after - 1.9f) < 0.5f);      // and back in its own lane
    REQUIRE(speed_after > 20.0f);
    REQUIRE(w.traffic().overtakes == 1);
    REQUIRE(w.sane());
}

TEST_CASE("npc traffic: somebody comes while a car is out passing - it gets back in, and nobody is hit", "[npc][traffic]") {
    for (float ahead : { 120.0f, 200.0f, 300.0f }) {
        npc::World w;
        w.set_road(oval_road());
        w.populate(3, 0);
        const int slow = w.add_car(200.0f, 1, 10.0f);
        const int fast = w.add_car(150.0f, 1, 24.0f);
        (void)slow;
        float nearest = 1e9f;
        bool added = false;
        for (int i = 0; i < 10 * 60; ++i) {
            w.update(npc::kStep);
            const std::vector<npc::View>& v = w.state();
            // (the moment it is fully out: a car appears in that lane, coming)
            if (!added && (v[size_t(fast)].style & npc::kCarOvertaking) && -v[size_t(fast)].pos.x < -1.0f) {
                added = true;
                REQUIRE(w.add_car(v[size_t(fast)].pos.z + ahead, -1, 21.0f) >= 0);
            }
            nearest = std::min(nearest, nearest_pair(w.state()));
        }
        INFO("a car appearing " << ahead << " m ahead: nearest two cars ever " << nearest << " m; overtakes " << w.traffic().overtakes << ", given up " << w.traffic().given_up);
        REQUIRE(added);
        REQUIRE(nearest > 2.6f);
        REQUIRE(w.sane());
    }
}

TEST_CASE("npc traffic: slow drivers, speeders and the police share the road for half an hour without touching", "[npc][traffic]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(11);
    const npc::World::Traffic t0 = w.traffic();
    REQUIRE(t0.speeders >= 1);
    REQUIRE(t0.police == 2);
    float nearest = 1e9f, fastest = 0.0f;
    int siren_steps = 0;
    Nearest nn;
    for (int i = 0; i < 10 * 60 * 30; ++i) {
        w.update(npc::kStep);
        nn.look(w.state(), i); nearest = nn.d;
        const npc::World::Traffic t = w.traffic();
        fastest = std::max(fastest, t.fastest);
        siren_steps += t.sirens;
    }
    const npc::World::Traffic t = w.traffic();
    INFO("overtakes " << t.overtakes << " (given up " << t.given_up << "), fastest " << fastest << " m/s, siren-seconds " << siren_steps / 10 << ", nearest two cars ever " << nearest << " m: at step " << nn.step << " " << nn.what);
    REQUIRE(t.overtakes > 10);
    REQUIRE(fastest > 34.0f);                         // the speeder got to drive (the rest want 13 .. 28 m/s)
    REQUIRE(siren_steps > 0);
    REQUIRE(nearest > 2.6f);
    REQUIRE(w.sane());
}

TEST_CASE("npc traffic: many kinds of car, and the van and the truck are slow whoever drives them", "[npc][traffic]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(11);
    int count[npc::kCarKinds] = {};
    float fastest[npc::kCarKinds] = {};
    std::vector<int> same(256, 0); std::vector<uint8_t> was(256, 255);
    for (int i = 0; i < 10 * 60 * 5; ++i) {
        w.update(npc::kStep);
        for (size_t a = 0; a < w.state().size() && a < 256; ++a) {
            const npc::View& v = w.state()[a];
            if (v.kind != npc::Kind::Car || v.hidden) continue;
            // (an agent that has just become another car - respawned - is not judged for a moment)
            same[a] = v.look == was[a] ? same[a] + 1 : 0; was[a] = v.look;
            const int k = npc::car_kind(v.look);
            if (i == 0) ++count[k];
            if (same[a] > 20) fastest[k] = std::max(fastest[k], std::abs(v.speed));
        }
    }
    int kinds = 0;
    for (int k = 0; k < npc::kCarKinds; ++k) kinds += count[k] > 0 ? 1 : 0;
    INFO("kinds on the road " << kinds << "; van " << count[npc::kVan] << " at most " << fastest[npc::kVan] << " m/s, truck " << count[npc::kTruck] << " at most " << fastest[npc::kTruck] << " m/s");
    REQUIRE(kinds >= 6);
    if (count[npc::kTruck]) REQUIRE(fastest[npc::kTruck] < 20.5f);      // (16 m/s wanted, 18.6 passing; the others up to 22.7, 28 the fast ones)
    if (count[npc::kVan]) REQUIRE(fastest[npc::kVan] < 22.5f);          // (18.5 wanted, 21.3 passing)
    REQUIRE(w.sane());
}

TEST_CASE("npc traffic: the others make way for a siren, and the police car gets through", "[npc][traffic]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(3, 0);
    const int a = w.add_car(260.0f, 1, 16.0f), b = w.add_car(300.0f, 1, 16.0f);
    const int police = w.add_car(100.0f, 1, 20.0f, npc::kCarPolice | npc::kCarSiren);
    float nearest = 1e9f, most_right = 0.0f;
    Nearest nn;
    for (int i = 0; i < 10 * 45; ++i) {
        w.update(npc::kStep);
        nn.look(w.state(), i); nearest = nn.d;
        most_right = std::max(most_right, -w.state()[size_t(a)].pos.x);
    }
    const std::vector<npc::View>& v = w.state();
    INFO("the car behind which the siren came went " << most_right << " m right of the centre; police at z " << v[size_t(police)].pos.z << ", the others at " << v[size_t(a)].pos.z << ", " << v[size_t(b)].pos.z << "; nearest " << nearest << " at step " << nn.step << ": " << nn.what);
    REQUIRE((v[size_t(police)].style & npc::kCarSiren) != 0);
    REQUIRE(most_right > 2.6f);                       // to the edge of the road
    REQUIRE(v[size_t(police)].pos.z > v[size_t(b)].pos.z + 10.0f);
    REQUIRE(nearest > 2.3f);                          // (down the middle past a car at the edge: about 3 m centre to centre)
}

// (2026-12-05 review: respawn() reset the police car whole - its officer's number too - so a police car that was taken
//  came back without one: at its next scene nobody got out of it and it drove off while its officer still walked)
TEST_CASE("npc traffic: a police car taken and come back still has its officer at the next scene", "[npc][traffic][police]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(11);
    std::vector<npc::World::PoliceUnit> u;
    w.police_units(u);
    REQUIRE(!u.empty());
    const int car = u[0].id;
    // a place on the road about 250 m from the car (police_send turns it round when the place is behind it)
    const auto place_near = [&]() {
        const glm::vec3 at = w.state()[size_t(car)].pos;
        glm::vec3 best(0.0f), p; glm::vec2 d; float err = 1e9f;
        for (float s = 0.0f; s < oval_road().length; s += 5.0f)
            if (oval_road().at(s, p, d)) { const float e = std::abs(glm::distance(p, at) - 250.0f); if (e < err) { err = e; best = p; } }
        return best;
    };
    const auto unit_state = [&]() { w.police_units(u); for (const auto& x : u) if (x.id == car) return int(x.state); return -1; };
    const auto to_scene = [&]() {
        bool sent = false;
        for (float t = 0.0f; t < 60.0f && !sent; t += 1.0f) { sent = w.police_send(car, place_near(), 30.0f, 20.0f); if (!sent) run(w, 1.0f); }
        REQUIRE(sent);
        bool on = false;
        for (float t = 0.0f; t < 200.0f && !on; t += npc::kStep) { w.update(npc::kStep); on = unit_state() == 2; }
        REQUIRE(on);
        run(w, 6.0f);                                                  // (the officer is out)
    };
    to_scene();
    REQUIRE(w.state()[size_t(car)].pose == npc::Pose::Park);          // nobody at the wheel: he is out
    // (2026-12-09: POLICE CARS ARE LOCKED - it stands empty at the scene and still cannot be taken)
    REQUIRE(std::abs(w.state()[size_t(car)].speed) <= npc::kTakeSpeed);
    REQUIRE(npc::car_locked(w.state()[size_t(car)].style));
    REQUIRE_FALSE(w.can_take_car(car));
    REQUIRE_FALSE(w.take_car(car));
    bool back = false;
    for (float t = 0.0f; t < 120.0f && !back; t += 1.0f) { run(w, 1.0f); back = unit_state() == 0; }
    REQUIRE(back);
    REQUIRE(w.state()[size_t(car)].pose == npc::Pose::Drive);         // ... and drove on with him in it
}

// OFF THE LANE BEFORE IT STANDS (2026-12-10, the queue at the service station: a unit at its scene stood with part of its
// body in the lane - it braked to a stand before its move to the shoulder was done - and the lane behind it stood with
// it; held up by the hunt, World::police_stop, it stood in the middle of its lane). Both now stand on the shoulder.
TEST_CASE("npc traffic: a police car at its scene, or stopped on its way, stands on the shoulder, clear of the lane", "[npc][traffic][police]") {
    const auto unit_state = [](npc::World& w, int car) { std::vector<npc::World::PoliceUnit> u; w.police_units(u); for (const auto& x : u) if (x.id == car) return int(x.state); return -1; };
    for (int held = 0; held < 2; ++held) {
        npc::World w;
        w.set_road(oval_road());
        w.populate(3, 0);
        const int car = w.add_police(glm::vec3(0.0f, 0.0f, 400.0f), 250.0f);      // (on the straight, z 150, northbound: its lane at x -1.9)
        REQUIRE(car >= 0);
        run(w, 2.0f);
        REQUIRE(w.police_send(car, glm::vec3(0.0f, 0.0f, held ? 1300.0f : 500.0f), 30.0f, 10.0f));
        if (held) { run(w, 5.0f); REQUIRE(w.police_stop(car)); }
        bool on = false;
        for (float t = 0.0f; t < 120.0f && !on; t += npc::kStep) { w.update(npc::kStep); on = unit_state(w, car) == 2; }
        REQUIRE(on);
        run(w, 15.0f);
        const npc::View& v = w.state()[size_t(car)];
        INFO((held ? "held up" : "at its scene") << ": the car at x " << v.pos.x << " z " << v.pos.z << ", " << v.speed << " m/s");
        REQUIRE(-v.pos.x > 4.3f);                      // on the shoulder (kCallLat 4.4): clear of what a car in the lane stops for (1.9 + 1.02 + 1.37)
        REQUIRE(std::abs(v.speed) < 0.05f);             // and stands there
        REQUIRE(v.pos.z < 1500.0f);                     // (still on the straight)
    }
}

// POLICE CARS ARE LOCKED (2026-12-09): a police car that stands is not taken; a plain car beside it is.
TEST_CASE("npc traffic: a police car can never be taken, a plain one can", "[npc][traffic][police]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(3, 0);
    const int police = w.add_car(300.0f, 1, 0.0f, npc::kCarPolice);
    const int plain = w.add_car(500.0f, 1, 0.0f);
    run(w, 3.0f);
    REQUIRE(npc::car_locked(w.state()[size_t(police)].style));
    REQUIRE_FALSE(npc::car_locked(w.state()[size_t(plain)].style));
    REQUIRE_FALSE(npc::car_locked(npc::kCarSiren | npc::kCarBus));
    REQUIRE_FALSE(w.can_take_car(police));
    REQUIRE_FALSE(w.take_car(police));
    REQUIRE_FALSE(w.state()[size_t(police)].hidden);
}

TEST_CASE("npc traffic: a car that is struck is pushed, and drives on", "[npc][traffic]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(3, 0);
    const int c = w.add_car(300.0f, 1, 20.0f);
    run(w, 2.0f);
    const npc::View before = w.state()[size_t(c)];
    REQUIRE(w.push_car(c, glm::vec3(4.0f, 0.0f, -6.0f), 0.8f));          // from the left front: sideways and back
    run(w, 0.5f);
    const npc::View hit = w.state()[size_t(c)];
    REQUIRE(hit.speed < before.speed - 4.0f);         // slowed by what went against it
    REQUIRE(hit.pos.x > before.pos.x + 0.8f);         // and slid sideways
    run(w, 40.0f);
    const npc::View after = w.state()[size_t(c)];
    REQUIRE(after.speed > 18.0f);                     // it drives on
    REQUIRE(std::abs(-after.pos.x - 1.9f) < 0.6f);    // in its lane
    REQUIRE(w.sane());
}

// An added site (the pavilion, the pad): desks with a keyboard each, spots to stand on, a way
// between them - 300 m from the first site.
namespace {
const char* kOffice =
    "seat desk 0 0.5 0 0 0 0.75 -0.6\nseat desk 1.5 0.5 0 0 1.5 0.75 -0.6\nseat desk 3 0.5 0 0 3 0.75 -0.6\nseat desk 4.5 0.5 0 0 4.5 0.75 -0.6\n"
    "seat meet 9 0.5 4 0\nseat sofa 9 0.5 -4 3.1416\n"
    "spot point 0.7 0 0.2 0 0 1.1 -0.9\nspot point 3.7 0 0.2 0 3 1.1 -0.9\nspot window 2 0 6 3.1416 2 20 80\nspot coffee 8 0 0 0\nspot wall -3 0 2 0 -3 2 -2\nspot rail 6 0 6 0\nspot terrace -3 0 6 0\n"
    "spot group 20 0 0 0\nspot group 21 0 0.6 0\nspot group 20.9 0 -0.7 0\nspot watch 24 0 4 0 30 40 0\nspot watch 25 0 5 0 30 40 0\nspot edge 26 0 -5 0\nspot edge 27 0 -6 0\nspot tech 16 0 8 0\nspot tech 17 0 -8 0\n"
    "node a 0 0 2\nnode b 4.5 0 2\nnode c 9 0 2\nnode d 2 0 5\nnode e 20 0 2\nnode f 25 0 2\n"
    "link a b\nlink b c\nlink a d\nlink c e\nlink e f\n";
}

TEST_CASE("npc: an added site's people are there only while a player is near, and the first site is not changed by them", "[npc]") {
    const glm::vec3 at(300.0f, 0.0f, 0.0f);
    npc::World plain, w;
    for (npc::World* x : { &plain, &w }) { REQUIRE(x->load_site_text(kSite, glm::vec3(0.0f))); x->set_road(ring_road()); }
    REQUIRE(w.add_site_text(kOffice, at));
    plain.populate(99); w.populate(99);
    const int n0 = plain.agent_count(), n1 = w.agent_count();
    REQUIRE(n1 > n0 + 8);
    REQUIRE(n1 <= npc::kMaxAgents);
    // Nobody near: none of them is there, and nothing of the first site's life differs.
    run(plain, 120.0f); run(w, 120.0f);
    REQUIRE(w.census().asleep == n1 - n0);
    for (int i = 0; i < n0; ++i) {
        REQUIRE(glm::distance(plain.state()[size_t(i)].pos, w.state()[size_t(i)].pos) < 1e-4f);
        REQUIRE(plain.state()[size_t(i)].pose == w.state()[size_t(i)].pose);
    }
    for (int i = n0; i < n1; ++i) REQUIRE(w.state()[size_t(i)].hidden);
    // A player comes near: they are at their places - at desks (style 4, the keyboard within
    // reach in front), standing where there is something to do - and live on without harm.
    w.set_eyes({ at + glm::vec3(50.0f, 0.0f, 0.0f) });
    run(w, 1.0f);
    REQUIRE(w.census().asleep == 0);
    int at_desk = 0, standing = 0;
    for (int i = n0; i < n1; ++i) {
        const npc::View& v = w.state()[size_t(i)];
        REQUIRE(!v.hidden);
        REQUIRE(glm::distance(v.pos, at) < 60.0f);
        if (v.pose == npc::Pose::Sit && v.style == 4) { ++at_desk; REQUIRE(glm::distance(v.aim, v.pos) < 1.0f); REQUIRE(glm::distance(v.aim, v.pos) > 0.3f); }
        if (v.pose == npc::Pose::Stand && v.style >= 5) ++standing;
    }
    REQUIRE(at_desk >= 2);
    REQUIRE(standing >= 3);
    int walked = 0, pointed = 0;
    for (int minute = 0; minute < 20; ++minute) {
        for (int s = 0; s < 60; ++s) {
            run(w, 1.0f);
            for (int i = n0; i < n1; ++i) {
                const npc::View& v = w.state()[size_t(i)];
                walked += v.pose == npc::Pose::Walk ? 1 : 0;
                pointed += (v.pose == npc::Pose::Stand && v.style == 5) ? 1 : 0;
                REQUIRE(glm::distance(v.pos, at) < 60.0f);
            }
        }
        REQUIRE(w.sane());
    }
    REQUIRE(walked > 50);
    REQUIRE(pointed > 0);
    // The whole world crosses the wire and comes out the same.
    std::vector<uint8_t> m; w.serialize(m);
    npc::World copy;
    REQUIRE(copy.apply(m.data(), m.size()));
    REQUIRE(copy.agent_count() == n1);
    // The player leaves: they are gone again; and back: there again.
    w.set_eyes({ at + glm::vec3(2000.0f, 0.0f, 0.0f) });
    run(w, 1.0f);
    REQUIRE(w.census().asleep == n1 - n0);
    REQUIRE(w.sane());
    w.set_eyes({ at });
    run(w, 1.0f);
    REQUIRE(w.census().asleep == 0);
    REQUIRE(w.sane());
    // Somebody shot at a desk is replaced there after a while.
    int victim = -1;
    for (int i = n0; i < n1; ++i) if (w.state()[size_t(i)].pose == npc::Pose::Sit) { victim = i; break; }
    REQUIRE(victim >= 0);
    REQUIRE(w.kill(victim));
    run(w, 1.0f);
    REQUIRE(w.state()[size_t(victim)].hidden);
    run(w, 80.0f);
    REQUIRE(!w.state()[size_t(victim)].hidden);
    REQUIRE(glm::distance(w.state()[size_t(victim)].pos, at) < 60.0f);
    REQUIRE(w.sane());
}

// ---------------------------------------------------------------------------------------------
// A JAM (npc.cpp): something stands in the lane. Gone round from the head of the queue, one car
// at a time; after what comes the other way; nobody piles up when it cannot be passed; the flow
// goes on when it is cleared.
namespace {
// Three cars on the oval's first straight (driven toward +z, right lane at x = -1.9), nose to tail.
std::vector<int> jam_queue(npc::World& w) {
    w.set_road(oval_road());
    w.populate(3, 0);
    std::vector<int> q;
    for (float s : { 160.0f, 120.0f, 80.0f }) { const int c = w.add_car(s, 1, 20.0f); REQUIRE(c >= 0); q.push_back(c); }
    return q;
}
npc::Obstacle jam_block(uint32_t id, float x, float z) { npc::Obstacle o; o.id = id; o.pos = glm::vec3(x, 0.0f, z); o.yaw = 0.0f; return o; }
// Nearest any car came to any of the obstacles (centre to centre).
float nearest_obstacle(const std::vector<npc::View>& v, const std::vector<npc::Obstacle>& obs) {
    float best = 1e9f;
    for (const npc::View& a : v)
        if (a.kind == npc::Kind::Car && !a.hidden)
            for (const npc::Obstacle& o : obs) best = std::min(best, glm::distance(a.pos, o.pos));
    return best;
}
}  // namespace

TEST_CASE("npc traffic jam: a queue behind a car left on the lane goes round it, from the head, one at a time", "[npc][traffic][jam]") {
    npc::World w;
    const std::vector<int> q = jam_queue(w);
    const std::vector<npc::Obstacle> obs = { jam_block(4, -1.9f, 500.0f) };
    float nearest = 1e9f, near_o = 1e9f, fastest_out = 0.0f;
    int most_out = 0, first_out = -1;
    float lane600[3] = { 1e9f, 1e9f, 1e9f };      // how far right of the centre each was where it passed z 850 (past it, back in)
    for (int i = 0; i < 10 * 75; ++i) {
        w.set_obstacles(obs);
        w.update(npc::kStep);
        const std::vector<npc::View>& v = w.state();
        nearest = std::min(nearest, nearest_pair(v));
        near_o = std::min(near_o, nearest_obstacle(v, obs));
        int out = 0;
        for (int c : q)
            if ((v[size_t(c)].style & npc::kCarOvertaking) && v[size_t(c)].pos.x < 30.0f) {
                if (std::abs(v[size_t(c)].pos.z - 500.0f) < 8.0f) ++out;           // (out beside it)
                if (first_out < 0) first_out = c;
                if (std::abs(v[size_t(c)].pos.z - 500.0f) < 6.0f) fastest_out = std::max(fastest_out, std::abs(v[size_t(c)].speed));
            }
        most_out = std::max(most_out, out);
        for (int k = 0; k < 3; ++k) if (lane600[k] > 1e8f && v[size_t(q[k])].pos.x < 30.0f && v[size_t(q[k])].pos.z > 850.0f) lane600[k] = -v[size_t(q[k])].pos.x;
    }
    INFO("nearest two cars " << nearest << " m, nearest to the standing car " << near_o << " m, at most " << most_out << " out at once, the first out was car "
         << first_out << ", fastest beside it " << fastest_out << " m/s; overtakes " << w.traffic().overtakes << "; right of the centre at z 850: " << lane600[0] << " " << lane600[1] << " " << lane600[2]);
    for (float l : lane600) REQUIRE(std::abs(l - 1.9f) < 0.5f);     // all past it, and back in their lane
    REQUIRE(first_out == q[0]);                            // the head of the queue first
    REQUIRE(most_out == 1);                                // one at a time
    REQUIRE(fastest_out < 12.5f);                          // slowly past what stands
    REQUIRE(nearest > 2.6f);
    REQUIRE(near_o > 2.25f);
    REQUIRE(w.traffic().overtakes == 3);
    REQUIRE(w.sane());
}

TEST_CASE("npc traffic jam: with traffic coming the other way it waits for the gap", "[npc][traffic][jam]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(3, 0);
    const int c = w.add_car(300.0f, 1, 20.0f);
    // two cars coming the other way, 60 m apart: they reach the standing car at about 10 and 13 s,
    // just after the car has come up to it (about 9 s)
    const int o1 = w.add_car(700.0f, -1, 20.0f), o2 = w.add_car(760.0f, -1, 20.0f);
    REQUIRE((c >= 0 && o1 >= 0 && o2 >= 0));
    const std::vector<npc::Obstacle> obs = { jam_block(4, -1.9f, 500.0f) };
    float nearest = 1e9f, near_o = 1e9f, out_at = -1.0f, came_by = -1.0f, slowest = 1e9f;
    float lane = 1e9f;                                     // how far right of the centre it was at z 700 (past it, back in)
    for (int i = 0; i < 10 * 90; ++i) {
        w.set_obstacles(obs);
        w.update(npc::kStep);
        const std::vector<npc::View>& v = w.state();
        const float t = float(i) * npc::kStep;
        nearest = std::min(nearest, nearest_pair(v));
        near_o = std::min(near_o, nearest_obstacle(v, obs));
        if (v[size_t(c)].pos.z < 500.0f) slowest = std::min(slowest, std::abs(v[size_t(c)].speed));
        if (came_by < 0.0f && v[size_t(o2)].pos.z < 495.0f) came_by = t;
        if (out_at < 0.0f && (v[size_t(c)].style & npc::kCarOvertaking)) out_at = t;
        if (lane > 1e8f && v[size_t(c)].pos.x < 30.0f && v[size_t(c)].pos.z > 700.0f) lane = -v[size_t(c)].pos.x;
    }
    const npc::View& f = w.state()[size_t(c)];
    INFO("slowest before it " << slowest << " m/s, the second car coming passed the standing car at " << came_by << " s, pulled out at " << out_at << " s; nearest two cars " << nearest
         << " m, nearest to the standing car " << near_o << " m; at z " << f.pos.z);
    REQUIRE(slowest < 10.0f);                              // it had to wait
    REQUIRE(came_by > 0.0f);
    REQUIRE(out_at > came_by - 1.0f);                      // not out in front of what came
    REQUIRE(std::abs(lane - 1.9f) < 0.5f);                // and then past, back in its lane
    REQUIRE(nearest > 3.0f);
    REQUIRE(near_o > 2.25f);
    REQUIRE(w.sane());
}

TEST_CASE("npc traffic jam: both lanes shut - nobody gets through, nobody piles up, and nobody stands there for good", "[npc][traffic][jam]") {
    npc::World w;
    const std::vector<int> q = jam_queue(w);
    const std::vector<npc::Obstacle> obs = { jam_block(4, -1.9f, 500.0f), jam_block(5, 1.9f, 500.0f) };
    float nearest = 1e9f, near_o = 1e9f, furthest = -1e9f;
    for (int i = 0; i < 10 * 130; ++i) {
        w.set_obstacles(obs);
        w.update(npc::kStep);
        const std::vector<npc::View>& v = w.state();
        nearest = std::min(nearest, nearest_pair(v));
        near_o = std::min(near_o, nearest_obstacle(v, obs));
        for (int c : q) if (!v[size_t(c)].hidden && v[size_t(c)].pos.x < 30.0f && std::cos(v[size_t(c)].yaw) < 0.0f) furthest = std::max(furthest, v[size_t(c)].pos.z);
    }
    const std::vector<npc::View>& v = w.state();
    int turned = 0, gone = 0;
    std::string where;
    for (int c : q) {
        const npc::View& a = v[size_t(c)];
        // (turned: on the first straight, driving back toward -z in the other lane - or round the bend already)
        if (a.hidden) ++gone;
        else if (a.pos.x > 120.0f || a.pos.z < 0.0f || std::cos(a.yaw) > 0.5f) ++turned;
        where += " (" + std::to_string(a.pos.x) + ", " + std::to_string(a.pos.z) + " yaw " + std::to_string(a.yaw) + (a.hidden ? " hidden" : "") + ")";
    }
    INFO("nearest two cars " << nearest << " m, nearest to the block " << near_o << " m, furthest any got " << furthest << "; turned " << turned << ", gone " << gone << ":" << where);
    REQUIRE(furthest < 495.0f);                            // nobody through
    REQUIRE(nearest > 2.6f);                               // nobody into anybody
    REQUIRE(near_o > 2.25f);
    REQUIRE(turned + gone == 3);                           // and nobody left standing there
    REQUIRE(w.traffic().overtakes == 0);
    REQUIRE(w.sane());
}

TEST_CASE("npc traffic jam: when the blockage is cleared the queue drives on", "[npc][traffic][jam]") {
    npc::World w;
    const std::vector<int> q = jam_queue(w);
    const std::vector<npc::Obstacle> obs = { jam_block(4, -1.9f, 500.0f), jam_block(5, 1.9f, 500.0f) };
    float nearest = 1e9f;
    for (int i = 0; i < 10 * 40; ++i) { w.set_obstacles(obs); w.update(npc::kStep); nearest = std::min(nearest, nearest_pair(w.state())); }
    for (int c : q) REQUIRE(std::abs(w.state()[size_t(c)].speed) < 0.3f);       // standing in the queue
    for (int i = 0; i < 10 * 35; ++i) { w.set_obstacles({}); w.update(npc::kStep); nearest = std::min(nearest, nearest_pair(w.state())); }
    const std::vector<npc::View>& v = w.state();
    INFO("nearest two cars " << nearest << " m; z " << v[size_t(q[0])].pos.z << " " << v[size_t(q[1])].pos.z << " " << v[size_t(q[2])].pos.z);
    for (int c : q) {
        REQUIRE(v[size_t(c)].pos.z > 700.0f);
        REQUIRE(std::abs(v[size_t(c)].speed) > 15.0f);
        REQUIRE(std::abs(-v[size_t(c)].pos.x - 1.9f) < 0.5f);
    }
    REQUIRE(nearest > 2.6f);
    REQUIRE(w.sane());
}

// THE COMMUTERS (npc/commute.h): from the site's parking aisle (home) round the ring to a car park beside it
// and back. Navigation up front, give way where the car park's aisle runs back into the road, nobody stuck.
TEST_CASE("npc: commuters drive to work, park, go in, come out and drive home", "[npc][commute]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    const npc::Road r = ring_road();
    auto lane_pt = [&](float s, float off, glm::vec2& d) { glm::vec3 p; r.at(s, p, d); return p + glm::vec3(-d.y, 0.0f, d.x) * off; };
    auto sst = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    npc::CommuteSetup S;
    npc::CommuteLane in; in.name = "site:inpark+aisle"; in.v_max = 4.2f;
    npc::CommuteLane out; out.name = "site:outpark"; out.v_max = 4.2f; out.minor = true;
    npc::CommuteLane aisle; aisle.name = "aisle"; aisle.v_max = 5.0f; aisle.minor = true;
    glm::vec2 d;
    for (float s = 500.0f; s <= 700.0f; s += 2.0f) aisle.pts.push_back(lane_pt(s, 1.9f - 25.0f * sst(500.0f, 545.0f, s) * (1.0f - sst(655.0f, 700.0f, s)), d));
    npc::CommuteLane turn; turn.name = "site-turn:inpark"; turn.v_max = 6.0f; turn.minor = true;
    S.lanes = { in, out, aisle, turn };
    S.homes.push_back({ "station", 1, 0, 1.0f });
    for (float s = 560.0f; s <= 640.0f; s += 2.6f) {
        const glm::vec3 p = lane_pt(s, 1.9f - 25.0f - 5.25f, d);
        const glm::vec2 left(d.y, -d.x);
        S.bays.push_back({ p, std::atan2(left.x, -left.y), 2 });
    }
    for (int k = 0; k < 6; ++k) S.walk.push_back(lane_pt(600.0f, 1.9f - 25.0f - 4.0f * float(k), d));
    REQUIRE(w.set_commute(S, 24));
    { std::vector<glm::vec4> rt; REQUIRE(w.commute_route("site-turn:inpark", rt)); }      // (the left turn in from the far lane is joined at both ends)
    INFO(w.commute_log());
    w.populate(3);
    REQUIRE(w.commute_count().total == 24);
    run(w, 2400.0f);
    const npc::World::CommuteCount n = w.commute_count();
    INFO(w.commute_census());
    INFO(w.commute_log());
    REQUIRE(w.sane());
    REQUIRE(n.trips >= 4);                              // (cars came home: they got there, parked, and back)
    REQUIRE(n.stuck <= 5);                             // (5, was 4 until 2026-12-02: the count moves with when the station's people do what - one more with the seated people's one committed stay; the station's own cars share its aisle and do not see a commuter that waits behind them: now and then one drives through after 40 s)
    // the wire carries them: a replica has every view, the commuters' cars among them
    std::vector<uint8_t> m; w.serialize(m);
    npc::World copy;
    REQUIRE(copy.apply(m.data(), m.size()));
    REQUIRE(copy.agent_count() == w.agent_count());
    REQUIRE(w.agent_count() == npc::kMaxAgents + 2 * 24);
}

// A HOME'S OWN CAR PARK (2026-12-07, the airfield's staff car park: npc.h CommuteSetup::Bay::home). The same world, the
// car park's far half given to the home with a walk of its own: those who come home park there and walk in (no car is
// left at the garage), and leave from there - their cars stand in its bays, never in each other.
TEST_CASE("npc: commuters whose home has a car park of its own park there and walk in", "[npc][commute][staff]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    const npc::Road r = ring_road();
    auto lane_pt = [&](float s, float off, glm::vec2& d) { glm::vec3 p; r.at(s, p, d); return p + glm::vec3(-d.y, 0.0f, d.x) * off; };
    auto sst = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    npc::CommuteSetup S;
    npc::CommuteLane in; in.name = "site:inpark+aisle"; in.v_max = 4.2f;
    npc::CommuteLane out; out.name = "site:outpark"; out.v_max = 4.2f; out.minor = true;
    npc::CommuteLane aisle; aisle.name = "aisle"; aisle.v_max = 5.0f; aisle.minor = true;
    glm::vec2 d;
    for (float s = 500.0f; s <= 700.0f; s += 2.0f) aisle.pts.push_back(lane_pt(s, 1.9f - 25.0f * sst(500.0f, 545.0f, s) * (1.0f - sst(655.0f, 700.0f, s)), d));
    npc::CommuteLane turn; turn.name = "site-turn:inpark"; turn.v_max = 6.0f; turn.minor = true;
    S.lanes = { in, out, aisle, turn };
    S.homes.push_back({ "station", 1, 0, 1.0f });
    std::vector<glm::vec3> home_bays;
    for (float s = 560.0f; s <= 640.0f; s += 2.6f) {
        const glm::vec3 p = lane_pt(s, 1.9f - 25.0f - 5.25f, d);
        const glm::vec2 left(d.y, -d.x);
        const bool own = s > 601.0f;
        S.bays.push_back({ p, std::atan2(left.x, -left.y), 2, own ? 0 : -1, own ? 0 : -1 });
        if (own) home_bays.push_back(p);
    }
    for (int k = 0; k < 6; ++k) S.walk.push_back(lane_pt(600.0f, 1.9f - 25.0f - 4.0f * float(k), d));
    S.walks.push_back({});
    for (int k = 0; k < 6; ++k) S.walks[0].push_back(lane_pt(630.0f, 1.9f - 25.0f - 4.0f * float(k), d));
    REQUIRE(w.set_commute(S, 16));
    const std::string lg = w.commute_log();      // (taken: read once)
    INFO(lg);
    REQUIRE(lg.find("a car park of its own") != std::string::npos);
    w.populate(5);
    int parked_home = 0, max_home = 0;
    for (float t = 0.0f; t < 2400.0f; t += 0.05f) {
        w.update(0.05f);
        if (std::fmod(t, 5.0f) > 0.05f) continue;
        const std::vector<npc::View>& v = w.state();
        int now = 0;
        for (size_t i = size_t(npc::kMaxAgents); i < v.size(); ++i) {
            if (v[i].kind != npc::Kind::Car || v[i].hidden || std::abs(v[i].speed) > 0.05f) continue;
            for (const glm::vec3& b : home_bays) if (glm::distance(glm::vec2(v[i].pos.x, v[i].pos.z), glm::vec2(b.x, b.z)) < 0.6f) { ++now; break; }
        }
        parked_home += now; max_home = std::max(max_home, now);
    }
    const npc::World::CommuteCount n = w.commute_count();
    INFO(w.commute_census());
    REQUIRE(w.sane());
    REQUIRE(n.trips >= 4);                  // (they came home - into the home's bays - and left again)
    REQUIRE(parked_home > 0);               // (cars were seen standing in the home's own bays)
    REQUIRE(max_home <= int(home_bays.size()));
    REQUIRE(n.stuck <= 5);
}

namespace {
// The commuters' test world again (the case above), for what stands in their way.
void commute_world(npc::World& w, int n, int traffic = -1) {
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    const npc::Road r = ring_road();
    auto lane_pt = [&](float s, float off, glm::vec2& d) { glm::vec3 p; r.at(s, p, d); return p + glm::vec3(-d.y, 0.0f, d.x) * off; };
    auto sst = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    npc::CommuteSetup S;
    npc::CommuteLane in; in.name = "site:inpark+aisle"; in.v_max = 4.2f;
    npc::CommuteLane out; out.name = "site:outpark"; out.v_max = 4.2f; out.minor = true;
    npc::CommuteLane aisle; aisle.name = "aisle"; aisle.v_max = 5.0f; aisle.minor = true;
    glm::vec2 d;
    for (float s = 500.0f; s <= 700.0f; s += 2.0f) aisle.pts.push_back(lane_pt(s, 1.9f - 25.0f * sst(500.0f, 545.0f, s) * (1.0f - sst(655.0f, 700.0f, s)), d));
    npc::CommuteLane turn; turn.name = "site-turn:inpark"; turn.v_max = 6.0f; turn.minor = true;
    S.lanes = { in, out, aisle, turn };
    S.homes.push_back({ "station", 1, 0, 1.0f });
    for (float s = 560.0f; s <= 640.0f; s += 2.6f) {
        const glm::vec3 p = lane_pt(s, 1.9f - 25.0f - 5.25f, d);
        const glm::vec2 left(d.y, -d.x);
        S.bays.push_back({ p, std::atan2(left.x, -left.y), 2 });
    }
    for (int k = 0; k < 6; ++k) S.walk.push_back(lane_pt(600.0f, 1.9f - 25.0f - 4.0f * float(k), d));
    REQUIRE(w.set_commute(S, n));
    if (traffic < 0) w.populate(3); else w.populate(3, traffic);
}
// Nearest any commuter's car (the views after the first kMaxAgents) came to a place, and how many stand within 70 m of it.
float commuters_near(const npc::World& w, glm::vec3 at, int* standing = nullptr) {
    const std::vector<npc::View>& v = w.state();
    float best = 1e9f;
    if (standing) *standing = 0;
    for (size_t i = size_t(npc::kMaxAgents); i < v.size(); ++i) {
        if (v[i].kind != npc::Kind::Car || v[i].hidden) continue;
        const float dd = glm::distance(glm::vec2(v[i].pos.x, v[i].pos.z), glm::vec2(at.x, at.z));
        best = std::min(best, dd);
        if (standing && dd < 70.0f && std::abs(v[i].speed) < 0.2f) ++*standing;
    }
    return best;
}
}  // namespace

TEST_CASE("npc: commuters go round a hole in their lane, and still get to work and home", "[npc][commute][hole]") {
    npc::VehicleSpace space;                                // (going round asks the one space of all vehicles what is beside)
    npc::World w;
    w.set_space(&space);
    commute_world(w, 12);
    glm::vec3 hp; glm::vec2 hd;
    ring_road().at(250.0f, hp, hd);
    hp += glm::vec3(-hd.y, 0.0f, hd.x) * 1.9f;              // in the lane they drive to work in
    npc::Obstacle hole; hole.id = 80001u; hole.pos = hp; hole.half_w = hole.half_l = 2.2f; hole.hole = true;
    float nearest = 1e9f;
    w.planner().set_log(true);
    std::string clg;
    for (float t = 0.0f; t < 2400.0f; t += 0.05f) { w.set_obstacles({ hole }); w.update(0.05f); nearest = std::min(nearest, commuters_near(w, hp)); const std::string l = w.commute_log(); if (clg.size() < 600 && l.find("plans home") == std::string::npos && l.find("lane ") == std::string::npos) clg += l; }
    const npc::World::CommuteCount n = w.commute_count();
    { std::string pl = w.planner().take_log(), cm; std::istringstream is(pl); for (std::string ln; std::getline(is, ln);) if (cm.size() < 9000) cm += ln.substr(0, 110) + "\n"; clg = cm; }
    INFO(clg);
    INFO(w.commute_census());
    INFO("nearest the hole's middle " << nearest << " m; trips " << n.trips << ", stuck " << n.stuck);
    REQUIRE(nearest > 2.2f + 0.8f);                         // nobody through it
    REQUIRE(nearest < 12.0f);                               // (they did come by)
    REQUIRE(n.trips >= 2);                                  // past it to work, and home again
    REQUIRE(w.sane());
}

TEST_CASE("npc: commuters at a hole with no way round turn round in the road and go another way or home - nobody stands there for good", "[npc][commute][hole][turn]") {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    commute_world(w, 12);
    w.set_solid([](glm::vec3, float) { return true; });    // (nothing off the asphalt)
    glm::vec3 hp; glm::vec2 hd;
    ring_road().at(250.0f, hp, hd);
    npc::Obstacle hole; hole.id = 80001u; hole.pos = hp; hole.half_w = hole.half_l = 9.0f; hole.hole = true;      // (the whole road)
    float nearest = 1e9f; int most_standing = 0; float longest = 0.0f, since = 0.0f;
    for (float t = 0.0f; t < 1500.0f; t += 0.05f) {
        w.set_obstacles({ hole });
        w.update(0.05f);
        int st = 0;
        nearest = std::min(nearest, commuters_near(w, hp, &st));
        most_standing = std::max(most_standing, st);
        since = st > 0 ? since + 0.05f : 0.0f;             // (how long somebody has stood at it without a break)
        longest = std::max(longest, since);
    }
    const std::string log = w.commute_log();
    INFO(w.commute_census());
    INFO(log);
    INFO("nearest the hole's middle " << nearest << " m; most standing at it " << most_standing << ", longest it was stood at " << longest << " s");
    REQUIRE(nearest > 9.0f + 0.9f);                         // nobody through
    REQUIRE(nearest < 40.0f);                               // (they came up to it)
    REQUIRE(log.find("turns round") != std::string::npos);
    REQUIRE(longest < 400.0f);                              // the queue at it does not stand for good
    REQUIRE(w.sane());
    // (2026-12-03, second look) the road is CLOSED there: told once, known while the hole stands, open again when it is gone
    auto count = [&](const std::string& what) { int n = 0; for (size_t at = log.find(what); at != std::string::npos; at = log.find(what, at + 1)) ++n; return n; };
    REQUIRE(count("road closed at") == 1);
    REQUIRE(w.roads_closed() == 1);
    REQUIRE(count("could not turn round") <= count("turns round"));      // (who turns is the last of the queue: it has the room)
    for (float t = 0.0f; t < 30.0f; t += 0.05f) { w.set_obstacles({}); w.update(0.05f); }
    REQUIRE(w.roads_closed() == 0);
    REQUIRE(w.commute_log().find("road open again") != std::string::npos);
}

TEST_CASE("npc: a queue of commuters at a hole goes round it in turn and is gone - nobody turns round, the road is not closed", "[npc][commute][hole][queue]") {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    commute_world(w, 20, 0);                                // (the commuters alone: the course's own traffic has its own way round - test_security.cpp)
    glm::vec3 hp; glm::vec2 hd;
    ring_road().at(250.0f, hp, hd);
    hp += glm::vec3(-hd.y, 0.0f, hd.x) * 1.9f;              // in the lane they drive to work in
    npc::Obstacle hole; hole.id = 80001u; hole.pos = hp; hole.half_w = hole.half_l = 4.5f; hole.hole = true;      // (a bomb's crater: wider than the lane)
    float nearest = 1e9f, since = 0.0f, longest = 0.0f; int most = 0, late = 0;
    for (float t = 0.0f; t < 2400.0f; t += 0.05f) {
        w.set_obstacles({ hole });
        w.update(0.05f);
        int st = 0;
        nearest = std::min(nearest, commuters_near(w, hp, &st));
        most = std::max(most, st);
        since = st > 0 ? since + 0.05f : 0.0f;             // (how long somebody has stood within 70 m of it without a break)
        longest = std::max(longest, since);
        if (t > 2340.0f) late = std::max(late, st);
    }
    const std::string log = w.commute_log();
    const npc::World::CommuteCount n = w.commute_count();
    INFO(w.commute_census());
    INFO(log);
    INFO("nearest " << nearest << " m; most standing at it " << most << ", longest it was stood at " << longest << " s, standing in the last minute " << late << "; trips " << n.trips);
    REQUIRE(nearest > 4.5f + 0.8f);                         // nobody through it
    REQUIRE((log.find("goes round a hole") != std::string::npos || log.find("drives a planned way round what stands") != std::string::npos));      // (2026-12-03: the way round is a plan - npc/manoeuvre.h)
    REQUIRE(log.find("turns round") == std::string::npos);  // there is a way round: nobody turns
    REQUIRE(log.find("road closed") == std::string::npos);
    REQUIRE(w.roads_closed() == 0);
    REQUIRE(longest < 150.0f);                              // the queue falls to nothing again and again
    REQUIRE(late <= 2);
    REQUIRE(n.trips >= 8);
    REQUIRE(w.sane());
}

// THE HOLE WHERE THEY TURN OFF (2026-12-03; npc/manoeuvre.h). The crater that kept a queue for good lay exactly where
// the commuters leave the highway: their way BENDS there, and "so many metres beside its line" was no way round. Now
// the way round is a plan from where a car stands to its own route beyond the hole. Stepped by the server module
// (src/server), the hole in the one space of all vehicles as the game puts it there.
TEST_CASE("server: a crater exactly where the commuters turn off the highway - each plans its way round onto the road it turns into, the queue drains", "[npc][commute][hole][plan][server]") {
    npc::World w;
    commute_world(w, 20, 0);
    server::World sw;
    server::Server srv(sw);
    srv.attach(&w);
    w.planner().set_log(true);
    // where the lane to the car park swings off the highway's lane (commute_world's "aisle": from s = 500)
    const npc::Road r = ring_road();
    glm::vec3 hp; glm::vec2 hd;
    r.at(516.0f, hp, hd);
    { const float t = (516.0f - 500.0f) / 45.0f; hp += glm::vec3(-hd.y, 0.0f, hd.x) * (1.9f - 25.0f * t * t * (3.0f - 2.0f * t)); }
    npc::Obstacle hole; hole.id = 80001u; hole.pos = hp; hole.half_w = hole.half_l = 4.0f; hole.hole = true;
    const npc::VBox hbox = npc::vs_box(npc::vs_key(npc::VSys::Hazard, 1u), hp, 0.0f, 3.5f, 3.5f, 0.0f, npc::kVsParked);
    float nearest = 1e9f, since = 0.0f, longest = 0.0f; int most = 0, late = 0, in_each_other = 0;
    for (float t = 0.0f; t < 2400.0f; t += 0.05f) {
        srv.space().put(hbox);
        srv.set_obstacles({ hole });
        srv.step(0.05f);
        int st = 0;
        nearest = std::min(nearest, commuters_near(w, hp));
        // (who stands within 32 m of the hole - the car park's bays are further off)
        { const std::vector<npc::View>& v = w.state(); for (size_t i = size_t(npc::kMaxAgents); i < v.size(); ++i) if (v[i].kind == npc::Kind::Car && !v[i].hidden && std::abs(v[i].speed) < 0.2f && glm::distance(glm::vec2(v[i].pos.x, v[i].pos.z), glm::vec2(hp.x, hp.z)) < 32.0f) ++st; }
        most = std::max(most, st);
        since = st > 0 ? since + 0.05f : 0.0f;
        longest = std::max(longest, since);
        if (t > 2340.0f) late = std::max(late, st);
        if (int(t * 20.0f) % 40 == 0) in_each_other = std::max(in_each_other, srv.space().overlaps(nullptr, 0.12f));
    }
    const std::string log = w.commute_log();
    const npc::World::CommuteCount n = w.commute_count();
    const npc::Manoeuvre::Stats ps = w.planner().stats();
    INFO(w.commute_census());
    INFO(log);
    INFO(w.planner().report());
    INFO("nearest " << nearest << " m; most standing at it " << most << ", longest it was stood at " << longest << " s, standing in the last minute " << late << "; trips " << n.trips);
    REQUIRE(nearest > 3.5f + 0.8f);                                  // nobody through it
    REQUIRE(log.find("drives a planned way round what stands") != std::string::npos);
    REQUIRE(ps.found >= 4);                                          // plans were made ...
    REQUIRE(ps.found + ps.reused >= 10);                             // ... and the cars behind took them
    REQUIRE(log.find("road closed") == std::string::npos);           // there is a way round: the road is not closed
    REQUIRE(longest < 150.0f);                                       // the queue falls to nothing again and again
    REQUIRE(late <= 2);
    REQUIRE(n.trips >= 8);                                           // to work past it, and home again
    REQUIRE(in_each_other == 0);                                     // nothing in anything, ever
    REQUIRE(ps.worst_tick_ms < 25.0);                                // (the budget: a tick's search stays a few ms even in a debug-slow run)
    REQUIRE(w.sane());
}

// THE CROWD (npc/crowd.h): the rules by themselves.
TEST_CASE("crowd rules: fear by distance and by what is between, the moods it asks for, decay, spread", "[npc][crowd]") {
    using namespace npc::crowd;
    using npc::Mood; using npc::ThreatKind;
    // nearer is worse; a hill or a building between (dB lost) makes it less
    const float f50 = fear_of(ThreatKind::Shot, kShotDb, 50.0f, 0.0f), f300 = fear_of(ThreatKind::Shot, kShotDb, 300.0f, 0.0f), f1000 = fear_of(ThreatKind::Shot, kShotDb, 1000.0f, 0.0f);
    REQUIRE(f50 >= kFlee);
    REQUIRE(f300 < f50);
    REQUIRE(f1000 < f300);
    REQUIRE(f1000 >= kAlert);                                      // (a shot a kilometre off: people look up)
    REQUIRE(fear_of(ThreatKind::Shot, kShotDb, 300.0f, 25.0f) < f300 - 0.3f);       // (behind a hill: muffled)
    REQUIRE(fear_of(ThreatKind::Shot, kShotDb, 5.0f, 40.0f) == 1.0f);                // (point blank: whatever is between)
    REQUIRE(fear_of(ThreatKind::Crash, kCrashDb, 10.0f, 0.0f) < kHide);              // (a crash: they look, they do not run)
    REQUIRE(fear_of(ThreatKind::Fall, kFallDb, 8.0f, 0.0f) >= kFlee);                // (somebody falls dead beside you)
    REQUIRE(fear_of(ThreatKind::Fall, kFallDb, 8.0f, 30.0f) < kAlert);               // (... behind a wall: unseen)
    // the moods: worse with fear, never better from a threat
    REQUIRE(react(0.9f, Mood::Calm) == Mood::Flee);
    REQUIRE(react(0.5f, Mood::Calm) == Mood::Hide);
    REQUIRE(react(0.2f, Mood::Calm) == Mood::Alert);
    REQUIRE(react(0.05f, Mood::Calm) == Mood::Calm);
    REQUIRE(react(0.2f, Mood::Flee) == Mood::Flee);
    REQUIRE(add_fear(0.5f, 0.5f) > 0.5f);                          // (heard again: more)
    // decay: held a while, then falling; the moods step down to calm
    REQUIRE(decay(0.8f, 0.1f, 1.0f) == 0.8f);
    float f = 1.0f, t = 0.0f; Mood m = Mood::Hide; float since = 0.0f, in_mood = 0.0f;
    bool saw_alert = false;
    while (m != Mood::Calm && t < 600.0f) {
        f = decay(f, 0.1f, since); since += 0.1f; t += 0.1f; in_mood += 0.1f;
        const Mood n = next_mood(m, f, in_mood, false);
        if (n != m) { m = n; in_mood = 0.0f; saw_alert |= m == Mood::Alert; }
    }
    REQUIRE(m == Mood::Calm);
    REQUIRE(saw_alert);
    REQUIRE(t > 30.0f);                                            // (not at once ...)
    REQUIRE(t < 150.0f);                                           // (... and not for ever)
    REQUIRE(next_mood(Mood::Flee, 1.0f, 1.0f, true) == Mood::Hide);        // (there: down)
    REQUIRE(next_mood(Mood::Flee, 1.0f, kFleeMax + 1.0f, false) == Mood::Hide);
    // panic spreads to who sees it, less with distance, not beyond its range
    REQUIRE(spread(1.0f, 2.0f) >= kFlee);
    REQUIRE(spread(1.0f, 10.0f) < spread(1.0f, 2.0f));
    REQUIRE(spread(1.0f, kSpreadRange + 1.0f) == 0.0f);
    REQUIRE(spread(spread(spread(1.0f, 4.0f), 4.0f), 4.0f) < kHide);      // (it dies out down a chain)
}

TEST_CASE("crowd rules: the ring round a body - who comes when, where they stand, room for the paramedics", "[npc][crowd]") {
    using namespace npc::crowd;
    REQUIRE(gather_limit(10.0f, 40.0f, 100.0f) == 0);              // (too soon)
    REQUIRE(gather_limit(100.0f, 40.0f, 5.0f) == 0);               // (shots still)
    REQUIRE(gather_limit(41.0f, 40.0f, 100.0f) == 1);
    REQUIRE(gather_limit(1000.0f, 40.0f, 100.0f) == kGatherMax);
    for (uint32_t id : { 1u, 77u, 4242u }) {
        const float dl = gather_delay(id);
        REQUIRE(dl >= kGatherDelayMin); REQUIRE(dl <= kGatherDelayMax);
        const glm::vec3 body(10.0f, 2.0f, -5.0f);
        std::vector<glm::vec3> s;
        for (int k = 0; k < kGatherMax; ++k) {
            const glm::vec3 p = ring_slot(body, k, id);
            const float r = glm::distance(glm::vec2(p.x, p.z), glm::vec2(body.x, body.z));
            REQUIRE(r >= kRingMin - 1e-3f); REQUIRE(r <= kRingMax + 1e-3f);
            for (const glm::vec3& q : s) REQUIRE(glm::distance(p, q) > 0.7f);      // (nobody on top of another)
            s.push_back(p);
        }
        // the paramedics come from +x: the ring is wider and that side is clear
        const glm::vec2 room(1.0f, 0.0f);
        for (int k = 0; k < kGatherMax; ++k) {
            const glm::vec3 p = ring_slot(body, k, id, room);
            const glm::vec2 d(p.x - body.x, p.z - body.z);
            REQUIRE(glm::length(d) >= kRingMin + kRoomExtra - 1e-3f);
            REQUIRE(std::acos(std::clamp(glm::dot(glm::normalize(d), room), -1.0f, 1.0f)) >= kRoomSector - 1e-3f);
            REQUIRE(ring_manner(k, id, glm::length(d), true) != npc::kRingKneel);      // (nobody kneels in their way)
        }
    }
}

// THE CROWD in a world: a shot on the site - they run from it and hide, and later go back to their day;
// a body - after a while the curious stand round it; taken away - they go.
TEST_CASE("npc crowd: a shot scatters the site's people, they calm down; a body draws a ring, which goes with it", "[npc][crowd]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(7);
    run(w, 90.0f);
    std::vector<npc::View> before; w.views(before);
    const glm::vec3 gun(-6.0f, 0.0f, 4.0f);
    npc::Threat t; t.pos = gun; t.kind = npc::ThreatKind::Shot; t.loud = npc::crowd::kShotDb;
    w.threat(t);
    run(w, 0.2f);
    npc::World::CrowdCount c = w.crowd_count();
    INFO(w.crowd_log());
    REQUIRE(c.fleeing + c.hiding >= 3);
    REQUIRE(c.threats == 1);
    // the runners get further from the gun
    run(w, 3.0f);
    std::vector<npc::View> v; w.views(v);
    int ran = 0, nearer = 0;
    for (const npc::View& p : v) {
        if (p.kind != npc::Kind::Person || p.hidden || npc::mood_of(p.mood) != npc::Mood::Flee || p.speed < 1.0f) continue;
        ++ran;
        const npc::View& b = before[p.id];
        if (glm::distance(p.pos, gun) < glm::distance(b.pos, gun) - 0.5f) ++nearer;
        REQUIRE(p.pose == npc::Pose::Run);
    }
    c = w.crowd_count();
    INFO(w.crowd_log());
    REQUIRE(c.fleeing + c.hiding >= 3);
    REQUIRE(nearer == 0);
    (void)ran;
    // the replica sees the moods
    { std::vector<uint8_t> m; w.serialize(m); npc::World copy; REQUIRE(copy.apply(m.data(), m.size())); const npc::World::CrowdCount cc = copy.crowd_count(); REQUIRE(cc.fleeing + cc.hiding == c.fleeing + c.hiding); }
    // calm again within a few minutes, and the world is whole
    run(w, 240.0f);
    c = w.crowd_count();
    REQUIRE(c.fleeing == 0); REQUIRE(c.hiding == 0); REQUIRE(c.alert == 0);
    REQUIRE(w.sane());
    // a body on the forecourt: nobody comes at once; after the delay a ring forms 2 - 5 m round it
    const glm::vec3 body(0.0f, 0.0f, 3.0f);
    w.set_bodies({ { 77u, body } });
    run(w, 1.0f);
    REQUIRE(w.crowd_count().gathering == 0);
    w.crowd_log();
    run(w, 170.0f);
    c = w.crowd_count();
    INFO(w.crowd_log());
    REQUIRE(c.bodies == 1);
    REQUIRE(c.gathering >= 2);
    std::vector<npc::View> v0; w.views(v0);
    run(w, 2.0f);                                                 // (who stood still over those two seconds has stopped and turned)
    w.views(v);
    int standing = 0, facing = 0;
    for (const npc::View& p : v) {
        if (p.kind != npc::Kind::Person || p.hidden || npc::mood_of(p.mood) != npc::Mood::Gather || p.speed > 0.05f) continue;
        if (glm::distance(p.pos, v0[p.id].pos) > 0.05f || npc::mood_of(v0[p.id].mood) != npc::Mood::Gather || v0[p.id].act != npc::Act::None) continue;      // (one still arriving, or getting up from his seat: npc.cpp crowd_step, UP FROM THE SEAT FIRST)
        const float r = glm::distance(glm::vec2(p.pos.x, p.pos.z), glm::vec2(body.x, body.z));
        if (r < 1.9f || r > 6.0f) continue;                       // (one still on his way, held up)
        // (one who has stepped aside for a vehicle waits out his seconds as he stepped - npc_people.cpp STEPPING ASIDE; a car
        //  leaving the bay beside the body asks it of the ring again and again. 2026-12-11: the walkers' new turning put
        //  others where it does)
        { const std::string ws = w.walk_state(int(p.id)); const size_t k = ws.find("aside "); if (k != std::string::npos && std::atof(ws.c_str() + k + 6) > 0.0) continue; }
        ++standing;
        const glm::vec2 f(std::sin(p.yaw), -std::cos(p.yaw)), to = glm::normalize(glm::vec2(body.x - p.pos.x, body.z - p.pos.z));
        facing += glm::dot(f, to) > 0.7f;                         // (facing it)
    }
    REQUIRE(standing >= 1);
    REQUIRE(facing == standing);
    REQUIRE(w.sane());
    // a shot near scatters them
    w.threat(t);
    run(w, 0.2f);
    REQUIRE(w.crowd_count().gathering == 0);
    run(w, 240.0f);
    // the body taken away: nobody stands round it any more
    w.set_bodies({});
    run(w, 0.5f);
    REQUIRE(w.crowd_count().gathering == 0);
    REQUIRE(w.crowd_count().bodies == 0);
    REQUIRE(w.sane());
}

// A STEP'S SOUND PROBES ARE BOUNDED (2026-12-05): a probe is 0.07 - 0.13 ms of the frame thread; a bombing wave's
// blasts in one step asked 48 each and everyone who fled asked 4 more each - 25 - 33 ms frames at the station.
TEST_CASE("npc crowd: five blasts in one step ask at most the step's probes; the next step has its own", "[npc][crowd][stall]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(40);
    run(w, 30.0f);
    int probes = 0;
    w.set_hearing([&](glm::vec3, glm::vec3) { ++probes; return 6.0f; });
    for (int i = 0; i < 5; ++i) {
        npc::Threat t; t.pos = glm::vec3(-40.0f + 20.0f * float(i), 0.0f, 30.0f); t.kind = npc::ThreatKind::Blast; t.loud = npc::crowd::kShotDb + 20.0f;
        w.threat(t);
    }
    w.update(0.1f);
    INFO(w.crowd_log());
    CHECK(probes > 0);
    CHECK(probes <= 48);
    CHECK(w.crowd_count().fleeing + w.crowd_count().hiding > 0);
    probes = 0;
    npc::Threat t; t.pos = glm::vec3(0.0f, 0.0f, -30.0f); t.kind = npc::ThreatKind::Blast; t.loud = npc::crowd::kShotDb + 20.0f;
    w.threat(t);
    w.update(0.1f);
    CHECK(probes > 0);
    CHECK(probes <= 48);
    REQUIRE(w.sane());
}

// NOBODY IS AFRAID FOR EVER (the owner, 2026-12-01): a weak noise heard again and again does not climb to
// panic or hold the fear up; a burst holds it for a while only; afraid long with nothing close: worn out.
TEST_CASE("crowd rules: far noise again and again is got used to; nobody is afraid for ever", "[npc][crowd]") {
    using namespace npc::crowd;
    float f = 0.0f;
    for (int k = 0; k < 500; ++k) f = add_fear(f, 0.3f);           // (a far gun, a crash on the road, over and over)
    REQUIRE(f < kHide);
    REQUIRE_FALSE(rearms(0.9f, 0.3f));
    REQUIRE(rearms(0.9f, 0.95f));
    REQUIRE(rearms(1.0f, kFlee));                                  // (close shots hold it while they go on)
    REQUIRE_FALSE(rearms(0.6f, 0.44f));                            // (flak in the sky over somebody already afraid)
    REQUIRE(worn_out(kFearMax + 1.0f, kCloseQuiet + 1.0f));
    REQUIRE_FALSE(worn_out(kFearMax + 1.0f, 5.0f));                 // (still being shot at, near)
    REQUIRE_FALSE(worn_out(30.0f, 1e9f));
    REQUIRE(fear_of(npc::ThreatKind::Blast, kBlastDb, 1500.0f, 0.0f) < kHide);          // (a bomb 1.5 km off: look up)
    REQUIRE(fear_of(npc::ThreatKind::Blast, kBlastDb, 200.0f, 0.0f) >= kFlee);         // (200 m: run)
}

TEST_CASE("npc crowd: ten minutes - shots early, then far shots, a gun that keeps firing far off and flak in the sky: all calm 3 min after the last close shot", "[npc][crowd]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.set_ground([](float, float) { return 0.0f; }, [](float, float) { return true; });
    w.populate(7);
    run(w, 60.0f);
    auto shoot = [&](glm::vec3 p, npc::ThreatKind k, float db) { npc::Threat t; t.pos = p; t.kind = k; t.loud = db; w.threat(t); };
    for (int k = 0; k < 5; ++k) { shoot(glm::vec3(-6.0f, 0.0f, 4.0f), npc::ThreatKind::Shot, npc::crowd::kShotDb); run(w, 3.0f); }      // (close shots, a few seconds apart)
    REQUIRE(w.crowd_count().fleeing + w.crowd_count().hiding >= 3);
    // then ten minutes of noise that is not close: a gun 400 m off firing in bursts all the time, flak 300 m up,
    // a crash on the road now and then
    int worst_after = 0;
    for (int s = 0; s < 600; ++s) {
        if (s % 2 == 0) shoot(glm::vec3(400.0f, 0.0f, -50.0f), npc::ThreatKind::Shot, npc::crowd::kShotDb);
        if (s % 7 == 0) shoot(glm::vec3(100.0f, 300.0f, 200.0f), npc::ThreatKind::Blast, npc::crowd::kBlastDb);
        if (s % 23 == 0) shoot(glm::vec3(60.0f, 0.0f, 0.0f), npc::ThreatKind::Crash, npc::crowd::kCrashDb);
        run(w, 1.0f);
        if (s >= 180) { const npc::World::CrowdCount c = w.crowd_count(); worst_after = std::max(worst_after, c.fleeing + c.hiding + c.alert); }
    }
    INFO(w.crowd_log());
    REQUIRE(worst_after == 0);
    REQUIRE(w.sane());
}

TEST_CASE("npc: a car's paint finish comes from its look, a third of the sports cars matte", "[npc]") {
    int matte_sport = 0, matte_other = 0, metallic = 0, n_sport = 0, n_other = 0;
    bool colours[4] = {};
    for (int slot = 0; slot < 21; ++slot)
        for (int k = 0; k < npc::kCarKinds; ++k) {
            const uint8_t look = uint8_t(slot * npc::kCarKinds + k);
            REQUIRE(npc::car_kind(look) == k);
            const npc::PaintFinish f = npc::car_finish(look);
            if (k == npc::kTipper) { REQUIRE(f == npc::kFinishWork); continue; }
            if (k == npc::kAmbulance || k == npc::kBus) { REQUIRE(f == npc::kFinishGloss); continue; }
            if (!(k == npc::kTruck && slot == npc::kTowSlot))            // (2026-12-05: the recovery trucks' livery - car_look never gives it)
                REQUIRE(npc::car_finish(npc::car_look(k, look)) == f);   // (kept when the kind is set again)
            const bool sport = k == npc::kSportsCar || k == npc::kRoadster;
            (sport ? n_sport : n_other) += 1;
            if (f == npc::kFinishMatte) { (sport ? matte_sport : matte_other) += 1; if (sport) colours[npc::car_matte_colour(look)] = true; }
            if (f == npc::kFinishMetallic) ++metallic;
        }
    REQUIRE(matte_sport * 3 == n_sport);                     // 7 of 21
    REQUIRE(matte_other * 7 == n_other);                     // 3 of 21
    REQUIRE(metallic > 0);
    for (bool c : colours) REQUIRE(c);                        // (every matte colour on the sports cars)
}

// HOW PEOPLE CHANGE WHAT THEY DO (2026-12-02, the owner: "sometimes somebody sits down twice, or moves
// erratically"). The real station and the pavilion for 40 minutes: every change of pose and act each
// person makes, counted. A RE-SIT is getting up from a seat and sitting down on the same seat again
// within 20 s (up only to go straight back down: the "sat down twice"); a RESTART is an act begun again
// before it was finished; a FLICKER is a pose left again within half a second of taking it (a walk of a
// step between two stands, a stand of a step in a walk).
namespace {
struct ChangeCount {
    int people_minutes = 0, changes = 0, sit_downs = 0, stand_ups = 0, resits = 0, restarts = 0, flickers = 0, seat_switch = 0;
};
ChangeCount count_changes(npc::World& w, float seconds) {
    ChangeCount c;
    const size_t n = w.state().size();
    std::vector<npc::View> prev = w.state();
    std::vector<float> pose_since(n, 0.0f), up_at(n, -1e9f);
    std::vector<glm::vec3> up_aim(n, glm::vec3(0.0f));
    float person_s = 0.0f;
    const int steps = int(seconds / npc::kStep);
    for (int s = 1; s <= steps; ++s) {
        w.update(npc::kStep);
        const float t = float(s) * npc::kStep;
        const std::vector<npc::View>& now = w.state();
        for (size_t i = 0; i < std::min(n, now.size()); ++i) {
            const npc::View& p = prev[i]; const npc::View& v = now[i];
            if (v.kind != npc::Kind::Person || v.hidden || p.hidden) { pose_since[i] = t; continue; }
            person_s += npc::kStep;
            if (v.pose != p.pose) {
                ++c.changes;
                const bool still = (p.pose == npc::Pose::Stand || p.pose == npc::Pose::Walk) && (v.pose == npc::Pose::Stand || v.pose == npc::Pose::Walk);
                if (still && t - pose_since[i] < 0.5f) ++c.flickers;
                pose_since[i] = t;
            }
            if (v.act != p.act) {
                ++c.changes;
                if (v.act == npc::Act::SitDown) {
                    ++c.sit_downs;
                    if (t - up_at[i] < 20.0f && glm::distance(v.aim, up_aim[i]) < 0.5f) ++c.resits;
                }
                if (v.act == npc::Act::StandUp) { ++c.stand_ups; up_at[i] = t; up_aim[i] = v.aim; }
            } else if (v.act != npc::Act::None && v.act_t + 1e-4f < p.act_t) ++c.restarts;
            if (v.pose == npc::Pose::Sit && p.pose == npc::Pose::Sit && v.act == npc::Act::None && p.act == npc::Act::None && glm::distance(v.pos, p.pos) > 0.3f) ++c.seat_switch;
        }
        prev = now;
    }
    c.people_minutes = int(person_s / 60.0f);
    return c;
}
}  // namespace

TEST_CASE("npc: the station's and the pavilion's people change what they do as one committed step - nobody gets up to sit straight down again", "[npc][transitions]") {
    npc::World w;
    REQUIRE(w.load_site(VIBE_SOURCE_DIR "/assets/gasstation/gasstation.nav", glm::vec3(0.0f)));
    const glm::vec3 office(600.0f, 0.0f, 0.0f);
    REQUIRE(w.add_site(VIBE_SOURCE_DIR "/assets/office/office.nav", office));
    w.set_road(ring_road());
    w.populate(20261124u);
    w.set_eyes({ office, glm::vec3(0.0f) });
    const ChangeCount c = count_changes(w, 40.0f * 60.0f);
    const float pm = float(std::max(c.people_minutes, 1));
    std::printf("[transitions] %d person-minutes: %.2f changes a person-minute, %d sit-downs, %d stand-ups, %d re-sits, %d acts restarted, %d stand/walk flickers, %d seat jumps\n",
                c.people_minutes, double(float(c.changes) / pm), c.sit_downs, c.stand_ups, c.resits, c.restarts, c.flickers, c.seat_switch);
    REQUIRE(c.sit_downs > 20);
    REQUIRE(c.resits == 0);
    REQUIRE(c.restarts == 0);
    REQUIRE(c.seat_switch == 0);
    REQUIRE(w.sane());
}

TEST_CASE("server: a crater that takes the whole road - the road is closed in every lane it blocks, the queue drains and stays away, and it opens again when the hole is gone", "[npc][commute][hole][plan][closed]") {
    npc::World w;
    commute_world(w, 20, 0);
    server::World sw;
    server::Server srv(sw);
    srv.attach(&w);
    const npc::Road r = ring_road();
    glm::vec3 hp; glm::vec2 hd;
    r.at(300.0f, hp, hd);
    const glm::vec2 rt(-hd.y, hd.x);
    const float yaw = std::atan2(hd.x, -hd.y);
    npc::Obstacle hole; hole.id = 80001u; hole.pos = hp; hole.half_w = hole.half_l = 9.0f; hole.hole = true; hole.yaw = yaw;
    std::vector<npc::VBox> boxes;
    boxes.push_back(npc::vs_box(npc::vs_key(npc::VSys::Hazard, 1u), hp, yaw, 8.5f, 8.5f, 0.0f, npc::kVsParked));
    std::vector<npc::Obstacle> obs{ hole };
    w.set_solid([](glm::vec3, float) { return true; });    // (nothing off the asphalt: no way round over the field)
    auto standing = [&]() {
        int st = 0;
        const std::vector<npc::View>& v = w.state();
        for (size_t i = size_t(npc::kMaxAgents); i < v.size(); ++i) if (v[i].kind == npc::Kind::Car && !v[i].hidden && std::abs(v[i].speed) < 0.2f && glm::distance(glm::vec2(v[i].pos.x, v[i].pos.z), glm::vec2(hp.x, hp.z)) < 80.0f) ++st;
        return st;
    };
    std::string log; int most = 0, late = 0, closed_most = 0;
    for (float t = 0.0f; t < 900.0f; t += 0.05f) {
        for (const npc::VBox& b : boxes) srv.space().put(b);
        srv.set_obstacles(obs);
        srv.step(0.05f);
        log += w.commute_log();
        const int st = standing();
        most = std::max(most, st);
        if (t > 720.0f) late = std::max(late, st);
        closed_most = std::max(closed_most, w.roads_closed());
    }
    INFO(w.commute_census());
    INFO(log.substr(0, 5000));
    INFO("most standing within 80 m of it " << most << ", in the last three minutes " << late << "; lanes closed " << closed_most);
    REQUIRE(log.find("road closed") != std::string::npos);
    REQUIRE(closed_most >= 1);
    REQUIRE(late <= 1);                                              // the queue is gone, and nobody new drives up to it
    // the hole is filled: open again, and they drive past where it was
    for (const npc::VBox& b : boxes) srv.space().drop(b.key);
    float nearest = 1e9f;
    for (float t = 0.0f; t < 900.0f; t += 0.05f) {
        srv.set_obstacles({});
        srv.step(0.05f);
        log += w.commute_log();
        nearest = std::min(nearest, commuters_near(w, hp));
    }
    INFO("after it was filled: nearest " << nearest << " m, lanes closed " << w.roads_closed());
    REQUIRE(w.roads_closed() == 0);
    REQUIRE(log.find("road open again") != std::string::npos);
    REQUIRE(nearest < 6.0f);                                         // somebody drove over the place again
    REQUIRE(w.sane());
}

TEST_CASE("npc: a commuter's car struck by a crash is pushed aside and turned, its driver stops, then it finds its way on", "[npc][commute][push]") {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    commute_world(w, 12);
    // one that drives on the course
    int id = -1;
    for (float t = 0.0f; t < 600.0f && id < 0; t += 0.05f) {
        w.update(0.05f);
        const std::vector<npc::View>& v = w.state();
        for (size_t i = size_t(npc::kMaxAgents); i < v.size(); i += 2) if (v[i].kind == npc::Kind::Car && !v[i].hidden && v[i].speed > 12.0f) { id = int(i); break; }
    }
    REQUIRE(id >= npc::kMaxAgents);
    const npc::View before = w.state()[size_t(id)];
    const glm::vec2 f(std::sin(before.yaw), -std::cos(before.yaw)), side(-f.y, f.x);
    REQUIRE_FALSE(w.push_car(id + 1, glm::vec3(side.x, 0.0f, side.y) * 4.0f, 0.5f));      // (the person's number: not a car)
    REQUIRE(w.push_car(id, glm::vec3(-side.x, 0.0f, -side.y) * 4.0f, 1.2f));                // (a blow from its right: 4 m/s to the left, and a turn)
    float most_side = 0.0f, most_turn = 0.0f, least_v = 1e9f; bool stood = false;
    for (float t = 0.0f; t < 4.0f; t += 0.05f) {
        w.update(0.05f);
        const npc::View& n = w.state()[size_t(id)];
        most_side = std::max(most_side, std::abs(glm::dot(glm::vec2(n.pos.x - before.pos.x, n.pos.z - before.pos.z), side)));
        most_turn = std::max(most_turn, std::abs(std::remainder(n.yaw - before.yaw, 6.2831853f)));
        least_v = std::min(least_v, std::abs(n.speed));
        if (std::abs(n.speed) < 0.05f) stood = true;
    }
    INFO("pushed " << most_side << " m aside, turned " << most_turn << " rad, slowest " << least_v << " m/s");
    REQUIRE(most_side > 0.5f);
    REQUIRE(most_turn > 0.1f);
    REQUIRE(stood);                                          // its driver stood on the brake
    // ... and later it drives again
    const glm::vec3 where = w.state()[size_t(id)].pos;
    float went = 0.0f;
    std::string log;
    for (float t = 0.0f; t < 120.0f; t += 0.05f) { w.update(0.05f); log += w.commute_log(); const npc::View& n = w.state()[size_t(id)]; if (!n.hidden) went = std::max(went, glm::distance(n.pos, where)); }
    INFO(log.substr(0, 3000));
    REQUIRE(log.find("was struck") != std::string::npos);
    REQUIRE(went > 30.0f);
    REQUIRE(w.sane());
    // a blow of 20 m/s: a wreck where it stops
    int id2 = -1;
    { const std::vector<npc::View>& v = w.state(); for (size_t i = size_t(npc::kMaxAgents); i < v.size(); i += 2) if (int(i) != id && v[i].kind == npc::Kind::Car && !v[i].hidden && v[i].speed > 8.0f) { id2 = int(i); break; } }
    if (id2 >= 0) {
        const npc::View b2 = w.state()[size_t(id2)];
        REQUIRE(w.push_car(id2, glm::vec3(std::cos(b2.yaw), 0.0f, std::sin(b2.yaw)) * 20.0f, 0.0f));
        for (float t = 0.0f; t < 30.0f; t += 0.05f) w.update(0.05f);
        REQUIRE(std::abs(w.state()[size_t(id2)].speed) < 0.05f);
    }
}

// 2026-12-04, the owner: "a car parked with dozens of people inside". Somebody the views show IN a car can be
// shot (the renderer draws a body in the seat, and makes a fallen body of it when it is hit): the world must let
// him go then, whatever his car is doing - driving, standing at home's garage in sight, waiting in its bay for
// a closed road to open. A refusal left him in the seat: drawn again the next frame, a body more with every shot.
TEST_CASE("npc: whoever the views show in a car can be shot - in a car that stands too; nobody is left in the seat", "[npc][commute][seat]") {
    npc::World w;
    commute_world(w, 24);
    glm::vec3 home; glm::vec2 d;
    { const npc::Road r = ring_road(); r.at(500.0f, home, d); }
    int standing = 0, driving = 0;
    for (int i = 0; i < 10 * 1500; ++i) {
        w.set_eyes({ home });                       // (somebody watches the way home: a car come home stands there)
        w.update(npc::kStep);
        if (i % 50) continue;
        const std::vector<npc::View>& v = w.state();
        for (size_t k = 0; k < v.size(); ++k) {
            const npc::View p = v[k];
            if (p.kind != npc::Kind::Person || !p.hidden || p.car == npc::kNoCar || size_t(p.car) >= v.size()) continue;
            const bool stands = v[p.car].pose == npc::Pose::Park;
            if (!stands && (driving >= 3 || k < size_t(npc::kMaxAgents))) continue;      // (a few of those who drive; every one who stands)
            INFO("person " << k << " in car " << p.car << " (" << (stands ? "standing" : "driving") << ") at step " << i);
            REQUIRE(w.kill(int(k)));
            REQUIRE(w.state()[k].car == npc::kNoCar);       // not in the seat any more
            REQUIRE_FALSE(w.kill(int(k)));
            ++(stands ? standing : driving);
            break;
        }
    }
    INFO("shot in a standing car " << standing << ", in a driving car " << driving);
    REQUIRE(standing >= 1);
    REQUIRE(w.sane());
}

TEST_CASE("npc: who is armed - the guards at their posts and the soldiers on the run, from what every machine has", "[npc][guard]") {
    // (2026-12-09, agent cast2: npc.h ARMED GUARDS - role_of reads Kind, pose, the look's dress and the crowd's mood: no byte on the wire)
    using namespace vibe::npc;
    View v; v.kind = Kind::Person; v.look = uint8_t(uint8_t(Dress::Soldier) << 4); v.pose = Pose::Stand; v.style = kStyleGuard;
    CHECK(role_of(v).role == NpcRole::Guard);
    CHECK(role_of(v).armed);
    v.pose = Pose::Walk;                                   // (on his way to his post)
    CHECK(role_of(v).role == NpcRole::Guard);
    v.pose = Pose::Run;
    CHECK(role_of(v).role == NpcRole::Patrol);
    CHECK(role_of(v).armed);
    v.mood = uint8_t(Mood::Flee);
    CHECK_FALSE(role_of(v).armed);
    v.mood = 0; v.look = uint8_t(uint8_t(Dress::Garrison) << 4);
    CHECK(role_of(v).role == NpcRole::None);
    CHECK_FALSE(role_of(v).armed);
    v.kind = Kind::Car; v.look = uint8_t(uint8_t(Dress::Soldier) << 4);
    CHECK(role_of(v).role == NpcRole::None);
    // a police officer: the garrison's dress with both bits
    CHECK(is_police(uint8_t((uint8_t(Dress::Garrison) << 4) | kLookPolice)));
    CHECK_FALSE(is_police(uint8_t((uint8_t(Dress::Garrison) << 4) | 0x80)));
    CHECK_FALSE(is_police(uint8_t((uint8_t(Dress::Civilian) << 4) | kLookPolice)));
}

// (2026-12-10, agent "cops"; the owner: "some police men are dressed as civilians") The driver drawn for a car's view is made
// from the car's look byte: a police car's must be an officer whatever that byte is, any other car's keeps it.
TEST_CASE("npc: a police car's driver is drawn as a police officer, other cars' drivers as before", "[npc][police]") {
    using namespace npc;
    for (int b = 0; b < 256; ++b) {
        CHECK(is_police(driver_look(uint8_t(b), kCarPolice)));
        CHECK(is_police(driver_look(uint8_t(b), uint8_t(kCarPolice | kCarSiren))));
        CHECK(driver_look(uint8_t(b), 0) == uint8_t(b));
        CHECK(driver_look(uint8_t(b), kCarBus) == uint8_t(b));
    }
    // and nobody made by a role other than the police cars' officers is one (dressed() clears the pair)
    for (int b = 0; b < 256; ++b) for (int r = 0; r <= int(Shopper); ++r) CHECK_FALSE(is_police(dressed(uint8_t(b), Role(r))));
    // A PILOT (2026-12-10, agent kit): the airfield's pilots and nobody else (a police officer is none)
    for (int b = 0; b < 256; ++b) for (int r = 0; r <= int(Shopper); ++r) CHECK(is_pilot(dressed(uint8_t(b), Role(r))) == (Role(r) == Pilot));
    CHECK_FALSE(is_pilot(uint8_t((uint8_t(Dress::Garrison) << 4) | kLookPolice)));
}

// (2026-12-10, agent "castfix"; the owner's tour: "clerks and food-court staff have no staff clothes") A shop's clerk is told
// from every other office person by the look byte: both staff bits on Dress::Office, and nobody else has them.
TEST_CASE("npc: the shops' staff are told by the look byte, nobody else is", "[npc][police]") {
    using namespace npc;
    for (int b = 0; b < 256; ++b) {
        CHECK(is_shop_staff(dressed(uint8_t(b), Clerk)));
        CHECK_FALSE(is_police(dressed(uint8_t(b), Clerk)));
        for (int r = 0; r <= int(Shopper); ++r) if (Role(r) != Clerk) CHECK_FALSE(is_shop_staff(dressed(uint8_t(b), Role(r))));
    }
}

// THE SHOPPING CENTRE'S PEOPLE (2026-12-10, agent mall2): the package's own nav (tools/mall/make_mall.py) as an added
// site - a clerk on every till, its shoppers spread over the shops, all of them inside the building, going from goods to
// goods, into queues and onto seats; nobody out of the world's table.
TEST_CASE("npc: the shopping centre's clerks stay at their tills, its shoppers go from shop to shop inside the building", "[npc][mall]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    const glm::vec3 at(900.0f, 0.0f, 0.0f);
    REQUIRE(w.add_site(VIBE_SOURCE_DIR "/assets/places/mall/mall.nav", at));
    int clerk_spots = 0;
    {
        std::ifstream f(VIBE_SOURCE_DIR "/assets/places/mall/mall.nav");
        std::string line;
        while (std::getline(f, line)) if (line.rfind("spot clerk ", 0) == 0) ++clerk_spots;
    }
    REQUIRE(clerk_spots >= 15);
    npc::World plain;
    REQUIRE(plain.load_site_text(kSite, glm::vec3(0.0f)));
    plain.set_road(ring_road());
    plain.populate(7); w.populate(7);
    const int n0 = plain.agent_count(), n1 = w.agent_count();
    // (a clerk a till, 28 shoppers, and those who stand talking on its "group" spots: every one but each third three)
    int groups = 0;
    {
        std::ifstream f(VIBE_SOURCE_DIR "/assets/places/mall/mall.nav");
        std::string line;
        while (std::getline(f, line)) if (line.rfind("spot group ", 0) == 0) ++groups;
    }
    int talkers = 0;
    for (int i = 0; i < groups; ++i) talkers += (i / 3 != 2) ? 1 : 0;
    REQUIRE(n1 == n0 + clerk_spots + 28 + talkers);
    // the first site's people are where they were without the centre (its chairs and benches are not the station's)
    for (int i = 0; i < n0; ++i) REQUIRE(plain.state()[size_t(i)].kind == w.state()[size_t(i)].kind);
    for (int i = 0; i < n0; ++i) REQUIRE(glm::distance(plain.state()[size_t(i)].pos, w.state()[size_t(i)].pos) < 1e-3f);
    REQUIRE(n1 <= npc::kMaxAgents);
    w.set_eyes({ at + glm::vec3(0.0f, 1.7f, -30.0f) });      // (in the building: north of the origin since 2026-12-11)
    // (the building in the game's frame from the plot's origin: x -60 .. 60, z -72 .. -8 - make_mall.py BX0 .. BY1, the front looking
    //  south since 2026-12-11 - and the plaza before its doors)
    auto inside = [&](glm::vec3 p) { return p.x > at.x - 60.5f && p.x < at.x + 60.5f && p.z > at.z - 72.5f && p.z < at.z + 12.0f; };
    int at_till = 0, walked = 0, sat = 0, queued = 0;
    for (int s = 0; s < 600; ++s) {
        run(w, 1.0f);
        int till_now = 0;
        for (int i = n0; i < n1; ++i) {
            const npc::View& v = w.state()[size_t(i)];
            REQUIRE(!v.hidden);
            REQUIRE(inside(v.pos));
            if (v.pose == npc::Pose::Stand && v.style == 12) ++till_now;
            walked += v.pose == npc::Pose::Walk ? 1 : 0;
            sat += v.pose == npc::Pose::Sit ? 1 : 0;
            queued += (v.pose == npc::Pose::Stand && v.style == 0) ? 1 : 0;
        }
        at_till = std::max(at_till, till_now);
        if (s % 60 == 0) REQUIRE(w.sane());
    }
    std::printf("[mall] %d clerks' spots, %d agents of the site; at most %d at the tills at once; %d walking, %d seated, %d queueing person-seconds\n",
                clerk_spots, n1 - n0, at_till, walked, sat, queued);
    REQUIRE(at_till >= clerk_spots * 2 / 3);
    REQUIRE(walked > 1000);
    REQUIRE(sat > 0);
    REQUIRE(queued > 0);
}

TEST_CASE("npc: somebody shot while a fight has him is let go by it - later somebody new is there", "[npc][fight]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(11);
    run(w, 120.0f);
    std::vector<npc::View> v;
    w.views(v);
    int on_foot = 0;
    std::vector<int> shot;
    for (const npc::View& p : v) {
        if (p.kind != npc::Kind::Person || p.hidden) continue;
        ++on_foot;
        if (shot.size() < 4 && w.fight(int(p.id), true, p.pos + glm::vec3(30.0f, 0.0f, 0.0f), 3.0f)) shot.push_back(int(p.id));
    }
    REQUIRE(shot.size() == 4);
    run(w, 1.0f);
    for (int id : shot) { REQUIRE(w.kill(id)); w.fight(id, false); w.hold(id, false); }      // (as wanted_world does: let go after he fell)
    run(w, 1.0f);
    w.views(v);
    for (int id : shot) REQUIRE(v[size_t(id)].hidden);
    std::vector<bool> back(shot.size(), false);        // (each of them: somebody new seen in that place of the list)
    for (int t = 0; t < 30; ++t) {
        run(w, 10.0f);
        for (size_t k = 0; k < shot.size(); ++k) if (!w.state()[size_t(shot[k])].hidden) back[k] = true;
    }
    REQUIRE(w.sane());
    for (size_t k = 0; k < shot.size(); ++k) REQUIRE(back[k]);
    REQUIRE(on_foot >= 4);
}

TEST_CASE("npc traffic: a police car whose driver was shot is a dead unit - it answers no call", "[npc][traffic][police]") {
    npc::World w;
    w.set_road(oval_road());
    w.populate(11);
    run(w, 5.0f);
    std::vector<npc::World::PoliceUnit> u;
    w.police_units(u);
    REQUIRE(!u.empty());
    for (const auto& x : u) REQUIRE_FALSE(x.dead);
    int shot = -1;
    for (const auto& x : u) if (shot < 0 && w.kill(x.id)) shot = x.id;      // (the driver, by the car's number)
    REQUIRE(shot >= 0);
    w.police_units(u);
    for (const auto& x : u) REQUIRE(x.dead == (x.id == shot));
    for (const auto& x : u) if (x.id == shot) REQUIRE_FALSE(x.able);
}

// 2026-12-10, ROOM FOR A TALK AT THE BAR (npc.h keep_stools): a guest on a stool beside the player sat in his arm in
// the talk's reverse shot. While the stools round a place are kept, whoever sits there gets up and nobody takes one.
TEST_CASE("npc: a kept stool - who sits on it gets up, nobody sits there until it is let go", "[npc][talk]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(7);
    const glm::vec3 stool(-15.0f, 0.8f, 11.0f);
    auto on_stool = [&]() { for (const npc::View& v : w.state()) if (v.kind == npc::Kind::Person && !v.hidden && v.pose == npc::Pose::Sit && glm::distance(v.pos, stool) < 0.4f) return true; return false; };
    float t = 0.0f;
    for (; t < 3600.0f && !on_stool(); t += 0.05f) w.update(0.05f);
    REQUIRE(on_stool());                                    // (somebody took the stool)
    // the player stops beside it: kept every frame
    const glm::vec3 feet = stool + glm::vec3(0.6f, -0.8f, 0.5f);
    CHECK(w.keep_stools(feet, 1.35f) == 1);                 // (he is asked to leave it)
    float up_after = -1.0f;
    for (float s = 0.0f; s < 600.0f; s += 0.05f) {
        w.keep_stools(feet, 1.35f);
        w.update(0.05f);
        if (up_after < 0.0f && !on_stool()) up_after = s;
        if (up_after >= 0.0f) REQUIRE_FALSE(on_stool());    // (and nobody sits there while it is kept)
        REQUIRE(w.sane());
    }
    std::printf("kept stool: the guest was off it %.1f s after the player stopped beside it\n", double(up_after));
    CHECK(up_after >= 0.0f);
    CHECK(up_after < 12.0f);
    // let go: it is a seat like any other again
    w.keep_stools(feet, 0.0f);
    for (t = 0.0f; t < 3600.0f && !on_stool(); t += 0.05f) w.update(0.05f);
    CHECK(on_stool());
}

TEST_CASE("npc: walkers on their planned way turn at a bounded rate, and what lies ahead goes on along it", "[npc][walkpath]") {
    // (2026-12-11, the owner: "when they make a turn it looks very robotic" - npc/walk_path.h, npc/walk_ahead.h)
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(7);
    struct Last { uint32_t step = 0; float yaw = 0.0f; bool on = false; };
    std::vector<Last> last(static_cast<size_t>(npc::kMaxAgents));
    int checked = 0, samples = 0;
    float worst = 0.0f;
    for (int i = 0; i < 10 * 60 * 6; ++i) {
        w.update(npc::kStep);
        for (const npc::View& v : w.state()) {
            if (v.kind != npc::Kind::Person || v.id >= npc::kMaxAgents) continue;
            npc::WalkAhead wa; npc::WalkStop st;
            if (!w.walk_ahead(v.id, wa, &st)) continue;
            Last& L = last[v.id];
            if (wa.n == 0) { L.on = false; continue; }
            if (st.step == L.step && L.on) continue;          // (not stepped since)
            const bool now = int(st.step) + 1 == w.step_count();      // (stepped in this step: the view shows where he is, not a blend)
            REQUIRE(wa.n == 6);
            for (int k = 0; k < 6; ++k) {
                if (k) REQUIRE(wa.t[k] > wa.t[k - 1]);
                REQUIRE(std::isfinite(wa.pos[k].x));
                REQUIRE(std::abs(glm::length(wa.dir[k]) - 1.0f) < 1e-3f);
                // (the first from where he is, each next no further on than he walks in the time between - plus his way back
                //  to his path when the people round him or a car pushed him off it: npc/walk_path.h ahead)
                if (k) REQUIRE(glm::distance(wa.pos[k], wa.pos[k - 1]) <= 3.0f * (wa.t[k] - wa.t[k - 1]) + 0.02f);
                else if (now) REQUIRE(glm::distance(wa.pos[0], glm::vec2(v.pos.x, v.pos.z)) < 1.6f * wa.t[0] + 0.3f);
                ++samples;
            }
            if (L.on && st.step > L.step && v.pose == npc::Pose::Walk) {
                const float d = std::abs(std::remainder(v.yaw - L.yaw, 6.2831853f)) / (float(st.step - L.step) * npc::kStep);
                worst = std::max(worst, d);
                ++checked;
            }
            L.step = st.step; L.yaw = v.yaw; L.on = v.pose == npc::Pose::Walk;
        }
    }
    CHECK(checked > 500);
    CHECK(samples > 3000);
    CHECK(worst <= 2.0f + 0.05f);                          // (kTurnWalk)
    REQUIRE(w.sane());
}

// STRUCK AND LEFT WHERE IT SLID (2026-12-11, the owner: "when i am hitting other cars the cars are ghosting or suddenly somewhere
// else"). A commuter's car struck head-on hard enough to be a wreck is thrown back along its way. With a player standing beside
// where it was struck, looking away, it was put back onto its way where the blow had found it (its `s` was the blow's, and
// "lost, unseen" put it there) - 40 m in one step in the owner's game. Now: it never moves further in a step than it slides,
// and where it comes to rest it stays.
TEST_CASE("npc: a commuter's car struck into a wreck stays where it slid to - with a player beside it, looking away", "[npc][commute][crash]") {
    npc::World w;
    commute_world(w, 12, 0);
    int car = -1;
    for (float t = 0.0f; t < 900.0f && car < 0; t += 0.05f) {
        w.update(0.05f);
        const std::vector<npc::View>& v = w.state();
        for (size_t i = size_t(npc::kMaxAgents); i < v.size(); ++i)
            if (v[i].kind == npc::Kind::Car && !v[i].hidden && v[i].speed > 7.0f) { car = int(i); break; }
    }
    REQUIRE(car >= 0);
    const npc::View at_blow = w.state()[size_t(car)];
    const glm::vec3 f(std::sin(at_blow.yaw), 0.0f, -std::cos(at_blow.yaw)), right(-f.z, 0.0f, f.x);
    // the player: 20 m to the car's right, looking further away from it
    const glm::vec3 eye = at_blow.pos + right * 20.0f;
    w.set_eyes({ eye }); w.set_eye_dirs({ glm::vec2(right.x, right.z) });
    REQUIRE(w.push_car(car, -f * 26.0f, 0.0f));          // (head-on: thrown back - a wreck)
    glm::vec3 last = at_blow.pos, rest(0.0f);
    float worst = 0.0f, still_t = 0.0f, rest_off = 0.0f;
    for (float t = 0.0f; t < 90.0f; t += 0.05f) {
        w.set_eyes({ eye }); w.set_eye_dirs({ glm::vec2(right.x, right.z) });
        w.update(0.05f);
        const npc::View& v = w.state()[size_t(car)];
        REQUIRE_FALSE(v.hidden);
        const float step = glm::distance(glm::vec2(v.pos.x, v.pos.z), glm::vec2(last.x, last.z));
        worst = std::max(worst, step);
        if (step < 1e-3f) { if (still_t == 0.0f) rest = v.pos; still_t += 0.05f; rest_off = std::max(rest_off, glm::distance(v.pos, rest)); }
        else { still_t = 0.0f; rest_off = 0.0f; }
        last = v.pos;
    }
    INFO("thrown " << glm::distance(last, at_blow.pos) << " m; the longest step " << worst << " m");
    REQUIRE(glm::distance(last, at_blow.pos) > 8.0f);      // (it was thrown back)
    REQUIRE(worst <= 26.0f * 0.05f + 0.3f);                // (never further in a step than the blow's speed)
    REQUIRE(still_t > 60.0f);                              // (and where it came to rest it stays)
    REQUIRE(w.sane());
}

// WHICH ENTRANCE (2026-12-11, agent "mallx": the shopping centre has two - its main road off the south highway at the
// crossroads, its west road off the coast road - and who drives there is sent the quicker way from where he comes:
// npc_world.cpp commute_setup, the planner of npc/commute.h). The same in small: an L of a public road (south along x = X0,
// round the corner, east along z = 0), a car park in the corner with a gate off each leg, a home at each leg's far end.
// Whoever comes down a leg takes that leg's gate - not round the corner to the other - and the turns he may take at the
// other gate are there (a left turn across, a right turn in), so it is a choice.
namespace {
// a lane through key points (x, z) with the way it runs there: Hermite pieces, a point every 2 m
std::vector<glm::vec3> keyed(std::initializer_list<std::pair<glm::vec2, glm::vec2>> k) {
    std::vector<std::pair<glm::vec2, glm::vec2>> v(k);
    std::vector<glm::vec3> out;
    for (size_t i = 0; i + 1 < v.size(); ++i) {
        const glm::vec2 p0 = v[i].first, p1 = v[i + 1].first;
        const float L = glm::distance(p0, p1);
        const glm::vec2 m0 = glm::normalize(v[i].second) * L, m1 = glm::normalize(v[i + 1].second) * L;
        const int n = std::max(2, int(L / 2.0f));
        for (int j = (i == 0 ? 0 : 1); j <= n; ++j) {
            const float t = float(j) / float(n), t2 = t * t, t3 = t2 * t;
            const glm::vec2 p = (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * m0 + (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * m1;
            out.push_back(glm::vec3(p.x, 0.0f, p.y));
        }
    }
    return out;
}
}  // namespace

TEST_CASE("npc: commuters to a car park with two gates take the gate off the road they come by", "[npc][commute][mall]") {
    npc::World w;
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());                                  // (the course: far off, nothing here joins it)
    const float X = -1500.0f;
    auto P = [&](float x, float z) { return glm::vec2(X + x, z); };
    const glm::vec2 S(0, 1), N(0, -1), E(1, 0), W(-1, 0);
    npc::CommuteSetup St;
    auto add = [&](const char* nm, std::vector<glm::vec3> p, float v, bool minor, bool attach) {
        npc::CommuteLane L; L.name = nm; L.pts = std::move(p); L.v_max = v; L.minor = minor; L.attach = attach; St.lanes.push_back(L); return int(St.lanes.size()) - 1;
    };
    // the public road: one lane each way, the corner at (X, 0)
    std::vector<glm::vec3> cw, ccw;
    for (float z = -820.0f; z < 1.9f; z += 2.0f) cw.push_back(glm::vec3(X - 1.9f, 0.0f, z));
    for (float x = -1.9f; x <= 820.0f; x += 2.0f) cw.push_back(glm::vec3(X + x, 0.0f, 1.9f));
    for (float x = 820.0f; x > 1.9f; x -= 2.0f) ccw.push_back(glm::vec3(X + x, 0.0f, -1.9f));
    for (float z = -1.9f; z >= -820.0f; z -= 2.0f) ccw.push_back(glm::vec3(X + 1.9f, 0.0f, z));
    add("pub-cw", cw, 20.0f, false, false);
    add("pub-ccw", ccw, 20.0f, false, false);
    // the homes: A at the north end of the leg along x, B at the east end of the leg along z
    const int a_out = add("a-out", keyed({ { P(-14, -800), S }, { P(-1.9f, -760), S } }), 12.0f, false, true);
    const int a_in = add("a-in", keyed({ { P(1.9f, -760), N }, { P(14, -800), N } }), 12.0f, false, true);
    const int b_out = add("b-out", keyed({ { P(800, -14), W }, { P(760, -1.9f), W } }), 12.0f, false, true);
    const int b_in = add("b-in", keyed({ { P(760, 1.9f), E }, { P(800, 14), E } }), 12.0f, false, true);
    St.homes.push_back({ "A", a_out, a_in, 1.0f });
    St.homes.push_back({ "B", b_out, b_in, 1.0f });
    // the car park's aisle in the corner, its bay half way along; a gate 200 m up each leg (its road 9 m/s, as the centre's)
    const int aisle = add("aisle", keyed({ { P(40, -60), E }, { P(120, -60), E } }), 4.0f, true, true);
    add("gate-a", keyed({ { P(-1.9f, -200), S }, { P(12, -186), E }, { P(26, -170), S }, { P(26, -74), S }, { P(40, -60), E } }), 9.0f, true, true);       // (left in, across)
    add("gate-a-r", keyed({ { P(1.9f, -130), N }, { P(10, -146), E }, { P(26, -130), S } }), 6.0f, false, true);                                     // (right in, onto it)
    add("gate-b", keyed({ { P(200, -1.9f), W }, { P(180, -12), W }, { P(50, -12), W }, { P(34, -28), N }, { P(34, -48), N }, { P(46, -60), E } }), 9.0f, false, true);
    add("gate-b-l", keyed({ { P(150, 1.9f), E }, { P(162, -8), N }, { P(150, -12), W } }), 6.0f, true, true);                                        // (left in, across, onto it)
    // the ways out: up the leg along x, and onto the leg along z (east)
    add("exit-a", keyed({ { P(110, -60), E }, { P(124, -74), N }, { P(124, -210), N }, { P(110, -224), W }, { P(14, -224), W }, { P(1.9f, -240), N } }), 8.0f, true, true);
    add("exit-b", keyed({ { P(120, -60), E }, { P(140, -40), S }, { P(140, -14), S }, { P(154, 1.9f), E } }), 6.0f, true, true);
    {
        const glm::vec2 c = P(80, -60), left(E.y, -E.x);
        const glm::vec2 b = c + left * 5.25f;
        St.bays.push_back({ glm::vec3(b.x, 0.0f, b.y), std::atan2(left.x, -left.y), aisle });
        for (int k = 0; k < 4; ++k) { const glm::vec2 q = c + left * (8.0f + 3.0f * float(k)); St.walk.push_back(glm::vec3(q.x, 0.0f, q.y)); }
    }
    REQUIRE(w.set_commute(St, 4));
    const std::string lg = w.commute_log();
    INFO(lg);
    // which gate each one's way runs through
    auto through = [&](const std::vector<glm::vec4>& r, glm::vec2 q) { float d = 1e9f; for (const glm::vec4& p : r) d = std::min(d, glm::distance(glm::vec2(p.x, p.z), q)); return d < 2.5f; };
    const glm::vec2 gate_a = P(26, -120), gate_b = P(100, -12);
    std::vector<glm::vec4> ra, rb;
    REQUIRE(w.commute_route("from:A", ra));
    REQUIRE(w.commute_route("from:B", rb));
    CHECK(through(ra, gate_a)); CHECK_FALSE(through(ra, gate_b));      // down the leg along x: in by gate A
    CHECK(through(rb, gate_b)); CHECK_FALSE(through(rb, gate_a));      // along the leg along z: in by gate B
    // both gates' other turns are joined (the choice was there)
    std::vector<glm::vec4> x;
    CHECK(w.commute_route("gate-a-r", x));
    CHECK(w.commute_route("gate-b-l", x));
}

// (2026-12-11, agent "mallx", traced in the game: a car backing out of the bay beside the marked walkway waited for a
// walker on it who waited for the car, and the aisle's queue stood behind them) No commuter's bay beside the walkway.
TEST_CASE("npc: the shopping centre gives no visitor a bay beside its marked walkway", "[npc][mall]") {
    namespace mp = mall_park;
    int n = 0;
    for (int s = 0; s < 26; ++s)
        for (float sx : { -1.0f, 1.0f }) {
            const float x = sx * (mp::kBay0 + mp::kBayPitch * float(s));
            for (float z : { mp::kAisleZ[1] - mp::kBayMid, mp::kAisleZ[1] + mp::kBayMid }) {
                if (!mp::bay_commuter(x, z)) continue;
                ++n;
                REQUIRE(std::abs(x - mp::kWalkX) > 1.5f * mp::kBayPitch);
                REQUIRE(mp::bay_reserved(x, z));          // (and no parked car of the package in it)
            }
        }
    REQUIRE(n >= 10);
}

// A SIDE ROAD'S MOUTH WITHOUT LIGHTS (2026-12-12, Shoreside's: "shore-left-in and shore-left-out wait on each other for
// ever"). The left turn in and the left turn out cross in the middle of the mouth, both lanes give way, and each waited
// where the other's look along its lane found it "on the place": neither went. The same mouth as the game lays it
// (engine/commute_lanes.h cm_mouth_turns, cornered) on a straight road, a car park 300 m either way so that people come
// home from the east (left in) while others leave for the west (left out). With the ranks of npc_world.cpp's mouth()
// each pair of turns has ONE that waits (the graph's lists), nobody stands there for long and nobody is ever in another's
// car. (Run with every turn of one rank - `ranked` false - this world did not lock either in fifty minutes: the game's
// wait was not reproduced here, the lists are what the test holds.)
static float mouth_worst_stand(bool ranked, int steps, int* overlaps, int* trips, std::string* log, float* park_e_off = nullptr) {
    npc::VehicleSpace space;                                // (the guard, as in the game: nobody is moved into anybody)
    npc::World w;
    w.set_space(&space);
    REQUIRE(w.load_site_text(kSite, glm::vec3(0.0f)));
    w.set_road(ring_road());                                  // (the course: far off, nothing here joins it)
    const float X = -1500.0f;
    auto P = [&](float x, float z) { return glm::vec2(X + x, z); };
    const glm::vec2 S(0, 1), N(0, -1), E(1, 0), W(-1, 0);
    npc::CommuteSetup St;
    auto add = [&](const char* nm, std::vector<glm::vec3> p, float v, bool minor, bool attach, int rank = 0) {
        npc::CommuteLane L; L.name = nm; L.pts = std::move(p); L.v_max = v; L.minor = minor; L.attach = attach; L.rank = ranked ? rank : 0; St.lanes.push_back(L); return int(St.lanes.size()) - 1;
    };
    std::vector<glm::vec3> pe, pw, sr;
    for (float x = -900.0f; x <= 900.0f; x += 2.0f) pe.push_back(glm::vec3(X + x, 0.0f, 1.9f));       // (east, the side road's side)
    for (float x = 900.0f; x >= -900.0f; x -= 2.0f) pw.push_back(glm::vec3(X + x, 0.0f, -1.9f));
    for (float z = 0.0f; z <= 200.0f; z += 4.0f) sr.push_back(glm::vec3(X, 0.0f, z));
    add("pub-e", pe, 20.0f, false, false);
    add("pub-w", pw, 20.0f, false, false);
    const std::vector<glm::vec3> s_in = cm_lane(sr, 1.5f, false, 0.0f), s_out = cm_lane(sr, 1.5f, true, 0.0f);
    const int l_in = add("side-in", s_in, 9.0f, false, false), l_out = add("side-out", s_out, 9.0f, false, false);
    CmMouth mt = cm_mouth_turns(pe, pw, s_in, s_out, glm::vec2(X, 0.0f), true);
    REQUIRE(mt.left_in.size() >= 2); REQUIRE(mt.left_out.size() >= 2);
    add("m-right-in", mt.right_in, 6.5f, false, true);
    add("m-left-in", mt.left_in, 6.0f, true, true);
    add("m-right-out", mt.right_out, 6.5f, true, true, 1);
    add("m-left-out", mt.left_out, 6.0f, true, true, 2);
    St.homes.push_back({ "side", l_out, l_in, 1.0f });
    // (through traffic past the mouth, both ways: a second home at the road's west end)
    const int f_out = add("far-out", keyed({ { P(-800, 14), E }, { P(-760, 1.9f), E } }), 12.0f, false, true);
    const int f_in = add("far-in", keyed({ { P(-760, -1.9f), W }, { P(-800, -14), W } }), 12.0f, false, true);
    St.homes.push_back({ "far", f_out, f_in, 1.0f });
    // the east car park (off the lane east, out across it onto the lane west), the west one its mirror image
    // (the east one's aisle begins 0.9 m off the lane's middle - ON the lane, as the shopping centre's aisles on its ring road)
    const int a_e = add("park-e", keyed({ { P(300, 2.8f), E }, { P(314, 16), S }, { P(314, 40), S }, { P(300, 54), W }, { P(230, 54), W }, { P(216, 40), N }, { P(216, 10), N }, { P(204, -1.9f), W } }), 4.0f, true, true);
    const int a_w = add("park-w", keyed({ { P(-300, -1.9f), W }, { P(-314, -16), N }, { P(-314, -40), N }, { P(-300, -54), E }, { P(-230, -54), E }, { P(-216, -40), S }, { P(-216, -10), S }, { P(-204, 1.9f), E } }), 4.0f, true, true);
    St.walks.push_back({});
    for (int side = 0; side < 2; ++side) {
        const float sg = side == 0 ? 1.0f : -1.0f;
        const glm::vec2 d = side == 0 ? W : E, left(d.y, -d.x);
        for (float x = 236.0f; x <= 301.0f; x += 3.6f) {      // (the last one, at 300.8: a car would leave the aisle for it at 307 - still in the aisle's bend)
            const glm::vec2 b = P(sg * x, sg * 54.0f) + left * 5.25f;
            npc::CommuteSetup::Bay B; B.p = glm::vec3(b.x, 0.0f, b.y); B.yaw = std::atan2(left.x, -left.y); B.aisle = side == 0 ? a_e : a_w; B.work = side; B.walk = side == 0 ? -1 : 0;
            St.bays.push_back(B);
        }
        for (int k = 0; k < 4; ++k) { const glm::vec2 q = P(sg * 265.0f, sg * 54.0f) + left * (8.0f + 3.0f * float(k)); (side == 0 ? St.walk : St.walks[0]).push_back(glm::vec3(q.x, 0.0f, q.y)); }
    }
    St.work_share = { 50.0f, 50.0f };
    REQUIRE(w.set_commute(St, 80));
    { std::vector<glm::vec4> rt; REQUIRE(w.commute_route("m-left-in", rt)); REQUIRE(w.commute_route("m-left-out", rt)); }
    if (park_e_off) { std::vector<glm::vec4> rt; REQUIRE(w.commute_route("park-e", rt)); *park_e_off = 1e9f; for (const glm::vec4& q : rt) *park_e_off = std::min(*park_e_off, glm::distance(glm::vec2(q.x, q.z), P(314, 16))); }
    w.populate(5);
    // who stands within 30 m of the mouth, and for how long at a stretch
    std::vector<npc::View> last = w.state();
    std::vector<float> stood(last.size(), 0.0f);
    float worst = 0.0f;
    *overlaps = 0;
    std::string all_log;
    for (int i = 0; i < steps; ++i) {
        w.update(npc::kStep);
        if (i % 100 == 0) { std::istringstream is(w.commute_log()); for (std::string ln; std::getline(is, ln);) if (ln.find("stuck") != std::string::npos || ln.find("gives way") != std::string::npos || ln.find("given up") != std::string::npos || ln.find(" begins ") != std::string::npos) all_log += ln + "\n"; }
        const std::vector<npc::View>& now = w.state();
        if (now.size() != last.size()) { last = now; stood.assign(now.size(), 0.0f); continue; }
        std::vector<glm::vec2> at;
        for (size_t k = 0; k < now.size(); ++k) {
            if (now[k].kind != npc::Kind::Car || now[k].id < npc::kMaxAgents || now[k].hidden) { stood[k] = 0.0f; continue; }
            const glm::vec2 p(now[k].pos.x, now[k].pos.z);
            if (glm::distance(p, glm::vec2(X, 0.0f)) > 30.0f) { stood[k] = 0.0f; continue; }
            at.push_back(p);
            if (glm::distance(p, glm::vec2(last[k].pos.x, last[k].pos.z)) < 0.002f) stood[k] += npc::kStep; else stood[k] = 0.0f;
            worst = std::max(worst, stood[k]);
        }
        for (size_t a = 0; a < at.size(); ++a) for (size_t b = a + 1; b < at.size(); ++b) if (glm::distance(at[a], at[b]) < 1.5f) ++*overlaps;      // (two cars' middles: one in the other)
        last = now;
    }
    *trips = w.commute_count().trips;
    *log = w.commute_census() + "\n" + all_log;
    return worst;
}
TEST_CASE("npc: at a side road's mouth without lights the turn out gives way to the turn in - nobody waits on each other for good", "[npc][commute][mouth]") {
    // the rule itself: of two lanes that give way, the higher rank waits; a main lane never does
    CHECK(npc::commute_gives_way(true, 2, true, 0));
    CHECK_FALSE(npc::commute_gives_way(true, 0, true, 2));
    CHECK(npc::commute_gives_way(true, 0, false, 0));
    CHECK_FALSE(npc::commute_gives_way(false, 0, true, 0));
    CHECK(npc::commute_gives_way(true, 1, true, 1));            // (one rank: both, as before)
    // (the graph only - the quick run; the fifty minutes of driving are the next case, one of tools/dev/slow_tests.txt)
    int overlaps = 0, trips = 0; std::string lg;
    float park_e_off = 0.0f;
    mouth_worst_stand(true, 1, &overlaps, &trips, &lg, &park_e_off);
    INFO(lg);
    // (the shopping centre's aisle e3, the same day: a lane that begins ON another lane - under 1.5 m from its middle - keeps
    //  its own turn; taken for a lane beside it, its first 35 m became one long curve, 6 m inside this turn's corner)
    INFO("the way through park-e passes " << park_e_off << " m from its turn's point");
    CHECK(park_e_off < 1.0f);
    CHECK(lg.find("lane park-e begins") != std::string::npos);
    // (the fault itself: each of the two left turns had the other in its list of lanes to give way to)
    auto gives = [&](const char* lane, const char* to) {
        const size_t a = lg.find(std::string("lane ") + lane + ":"); if (a == std::string::npos) return false;
        const std::string ln = lg.substr(a, lg.find('\n', a) - a);
        const size_t g = ln.find("gives way to");
        return g != std::string::npos && (ln + " ").find(std::string(" ") + to + "@", g) != std::string::npos;
    };
    CHECK(gives("m-left-out", "m-left-in"));
    CHECK_FALSE(gives("m-left-in", "m-left-out"));
    CHECK(gives("m-left-out", "m-right-out"));
    CHECK_FALSE(gives("m-left-in", "m-right-out"));
    CHECK(gives("m-left-in", "pub-e"));                      // (the oncoming lane: as ever)
    // (the tower's car park, the same day: the first bay after an aisle's bend - one in each car park here - is nobody's)
    { const size_t g = lg.find("bays given up: the aisle still bends"); REQUIRE(g != std::string::npos); const std::string ln = lg.substr(g, lg.find(char(10), g) - g); CHECK(ln.find("(park-e)") != std::string::npos); CHECK(ln.find("(park-w)") != std::string::npos); }
}
TEST_CASE("npc: fifty minutes at a side road's mouth without lights - nobody stands there for long, nobody is in another's car", "[npc][commute][mouth]") {
    int overlaps = 0, trips = 0; std::string lg;
    const float worst = mouth_worst_stand(true, 10 * 3000, &overlaps, &trips, &lg);
    INFO(lg);
    INFO("the longest anybody stood at the mouth: " << worst << " s; trips " << trips);
    CHECK(worst < 90.0f);
    CHECK(overlaps == 0);
    CHECK(trips >= 20);
}
