// npc/door.h: one door for the whole world (2026-12-04, "all doors in the game should be open or closed. and
// with 'e' we can open doors"): its state machine, what stops a walker, who may use it, the wire.
#include "npc/door.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace vibe::door;
using Catch::Approx;

namespace {
Def swing() { Def d; d.hinge = glm::vec3(10.0f, 2.0f, 5.0f); d.yaw = 0.0f; d.width = 0.9f; d.height = 2.05f; d.travel = 1.57079633f; d.time = 1.0f; return d; }
void run(const Def& d, State& s, float seconds, bool blocked = false, bool near_ = false) { for (float t = 0.0f; t < seconds; t += 0.02f) step(d, s, 0.02f, blocked, near_); }
}

TEST_CASE("door: a press opens it, another shuts it, and it takes its time", "[door]") {
    const Def d = swing();
    State s = initial(d);
    CHECK(s.open == 0.0f);
    CHECK(use(d, s) == Use::Opens);
    run(d, s, 0.5f);
    CHECK(s.open > 0.3f); CHECK(s.open < 0.7f);
    run(d, s, 1.0f);
    CHECK(s.open == Approx(1.0f));
    CHECK(use(d, s) == Use::Shuts);
    run(d, s, 2.0f);
    CHECK(s.open == 0.0f);
    // pressed while it moves: it turns back from where it is
    use(d, s); run(d, s, 0.4f);
    const float at = s.open;
    CHECK(use(d, s) == Use::Shuts);
    step(d, s, 0.02f, false, false);
    CHECK(s.open < at);
}

TEST_CASE("door: the events of a step are what the sounds are made from", "[door]") {
    const Def d = swing();
    State s;
    use(d, s);
    CHECK((step(d, s, 0.02f, false, false) & kEvStart) != 0);
    CHECK(step(d, s, 0.02f, false, false) == 0);
    uint8_t all = 0;
    for (int i = 0; i < 100; ++i) all |= step(d, s, 0.02f, false, false);
    CHECK((all & kEvOpen) != 0);
    use(d, s);
    all = 0;
    for (int i = 0; i < 100; ++i) all |= step(d, s, 0.02f, false, false);
    CHECK((all & kEvStart) != 0);
    CHECK((all & kEvShut) != 0);
}

TEST_CASE("door: a locked door rattles and stays shut", "[door]") {
    Def d = swing(); d.flags = kLocked | kStartsOpen;
    State s = initial(d);
    CHECK(s.open == 0.0f);
    CHECK(use(d, s) == Use::Locked);
    CHECK(use(d, s) == Use::Locked);
    CHECK(s.rattle == 2);
    run(d, s, 1.0f, false, true);
    CHECK(s.open == 0.0f);
    Box b[kMaxBoxes];
    CHECK(boxes(d, s.open, b, kMaxBoxes) == 1);
}

TEST_CASE("door: it never shuts on somebody, and a closer shuts it behind him", "[door]") {
    Def d = swing(); d.close_after = 2.0f;
    State s;
    use(d, s);
    run(d, s, 1.2f);
    REQUIRE(s.open == Approx(1.0f));
    // somebody stands in the doorway: the closer waits
    run(d, s, 5.0f, true);
    CHECK(s.open == Approx(1.0f));
    // he has gone: it shuts
    run(d, s, 4.0f, false);
    CHECK(s.open == 0.0f);
    CHECK(s.want == 0);
    // without a closer it stays as it was left
    d.close_after = 0.0f;
    use(d, s); run(d, s, 30.0f);
    CHECK(s.open == Approx(1.0f));
}

TEST_CASE("door: a shop's door opens for whoever comes near, a door on a path for the people of the NPC world", "[door]") {
    Def a; a.kind = Kind::Slide; a.flags = kAuto; a.width = 1.1f; a.travel = 1.05f; a.time = 0.8f;
    State s = initial(a);
    run(a, s, 1.0f, false, true);
    CHECK(s.open == Approx(1.0f));
    run(a, s, 3.0f, false, true);          // while somebody stands there it stays open
    CHECK(s.open == Approx(1.0f));
    run(a, s, 4.0f, false, false);
    CHECK(s.open == 0.0f);
    // a hinged door on somebody's way: opened for him, shut again kNpcClose after he has passed
    Def n = swing(); n.flags = kNpcOpens;
    State t = initial(n);
    run(n, t, 1.2f, false, true);
    CHECK(t.open == Approx(1.0f));
    run(n, t, kNpcClose - 1.0f, false, false);
    CHECK(t.open == Approx(1.0f));
    run(n, t, 3.0f, false, false);
    CHECK(t.open == 0.0f);
    // ... but one a player opened by hand stays open
    use(n, t); run(n, t, 30.0f);
    CHECK(t.open == Approx(1.0f));
}

TEST_CASE("door: the leaf's place - it swings about its hinge, slides along its line, rolls up", "[door]") {
    Def d = swing();
    glm::vec3 a, b;
    leaf_line(d, 0.0f, a, b);
    CHECK(b.x == Approx(10.9f)); CHECK(b.z == Approx(5.0f));
    leaf_line(d, 1.0f, a, b);                       // a quarter turn, yaw growing: toward -z
    CHECK(b.x == Approx(10.0f).margin(1e-4)); CHECK(b.z == Approx(4.1f));
    const glm::vec4 tip = leaf_matrix(d, 1.0f) * glm::vec4(d.width, 0.0f, 0.0f, 1.0f);
    CHECK(tip.x == Approx(b.x).margin(1e-4)); CHECK(tip.z == Approx(b.z).margin(1e-4)); CHECK(tip.y == Approx(2.0f));
    d.travel = -1.57079633f;
    leaf_line(d, 1.0f, a, b);
    CHECK(b.z == Approx(5.9f));
    Def s; s.kind = Kind::Slide; s.hinge = glm::vec3(0.0f); s.yaw = 1.57079633f; s.width = 1.0f; s.travel = 1.0f;
    leaf_line(s, 1.0f, a, b);                       // dir = (0, 0, -1)
    CHECK(a.z == Approx(-1.0f)); CHECK(b.z == Approx(-2.0f));
    Def r; r.kind = Kind::Roll; r.height = 2.2f; r.width = 2.8f; r.travel = 0.94f;
    CHECK(leaf_bottom(r, 0.0f) == 0.0f);
    CHECK(leaf_bottom(r, 1.0f) == Approx(2.2f * 0.94f));
    const glm::vec4 foot = leaf_matrix(r, 1.0f) * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), top = leaf_matrix(r, 1.0f) * glm::vec4(0.0f, 2.2f, 0.0f, 1.0f);
    CHECK(foot.y == Approx(2.2f * 0.94f)); CHECK(top.y == Approx(2.2f));
}

TEST_CASE("door: what stops a walker moves with the leaf", "[door]") {
    const Def d = swing();
    Box b[kMaxBoxes];
    // shut, along an axis: one thin box in the frame
    REQUIRE(boxes(d, 0.0f, b, kMaxBoxes) == 1);
    CHECK(b[0].lo.x < 10.0f); CHECK(b[0].hi.x > 10.9f);
    CHECK(b[0].hi.z - b[0].lo.z < 0.12f);
    CHECK(b[0].lo.y == Approx(2.0f)); CHECK(b[0].hi.y == Approx(4.05f));
    // half open: a stair of small boxes along the leaf, none far off its line
    const int n = boxes(d, 0.5f, b, kMaxBoxes);
    CHECK(n >= 3);
    glm::vec3 a, e;
    leaf_line(d, 0.5f, a, e);
    for (int i = 0; i < n; ++i) {
        const glm::vec3 c = 0.5f * (b[i].lo + b[i].hi);
        CHECK(seg_dist_xz(c, a, e) < 0.05f);
        CHECK(b[i].hi.x - b[i].lo.x < 0.36f);
    }
    // open: the doorway is free, the leaf stands along the wall beside it
    REQUIRE(boxes(d, 1.0f, b, kMaxBoxes) == 1);
    const glm::vec3 mid = doorway(d);
    CHECK((b[0].hi.x < mid.x - 0.3f || b[0].lo.x > mid.x + 0.3f || b[0].hi.z < mid.z - 0.01f || b[0].lo.z > mid.z + 0.01f));
    // a garage's curtain: a wall while it is down, nothing once one can walk under it
    Def r; r.kind = Kind::Roll; r.height = 2.2f; r.width = 2.8f; r.travel = 0.94f;
    CHECK(boxes(r, 0.0f, b, kMaxBoxes) == 1);
    CHECK(boxes(r, 0.4f, b, kMaxBoxes) == 1);
    CHECK(b[0].lo.y > 0.5f);
    CHECK(boxes(r, 1.0f, b, kMaxBoxes) == 0);
}

TEST_CASE("door: who stands in its way shut", "[door]") {
    const Def d = swing();                          // opens toward -z by a quarter turn
    CHECK(in_way(d, 1.0f, glm::vec3(10.4f, 2.0f, 4.6f), 0.3f));      // inside the swept quarter
    CHECK_FALSE(in_way(d, 1.0f, glm::vec3(10.4f, 2.0f, 6.0f), 0.3f)); // on the other side of the wall, clear of the leaf
    CHECK_FALSE(in_way(d, 1.0f, glm::vec3(12.5f, 2.0f, 4.6f), 0.3f)); // beyond the leaf's reach
    CHECK(in_way(d, 1.0f, glm::vec3(10.45f, 2.0f, 5.1f), 0.3f));      // in the doorway itself
    CHECK_FALSE(in_way(d, 1.0f, glm::vec3(10.4f, 6.0f, 4.6f), 0.3f)); // a storey up
    CHECK_FALSE(in_way(d, 0.0f, glm::vec3(10.4f, 2.0f, 4.4f), 0.3f)); // shut: nothing to sweep
    Def s; s.kind = Kind::Slide; s.width = 1.1f; s.travel = 1.05f;
    CHECK(in_way(s, 1.0f, glm::vec3(0.5f, 0.0f, 0.1f), 0.3f));
    CHECK_FALSE(in_way(s, 1.0f, glm::vec3(0.5f, 0.0f, 1.0f), 0.3f));
}

TEST_CASE("door: within reach and looked at", "[door]") {
    const Def d = swing();
    const glm::vec3 eye(10.45f, 3.6f, 6.5f);        // 1.5 m before the door, at eye height
    CHECK(reach(d, 0.0f, eye, glm::vec3(0.0f, 0.0f, -1.0f)) == Approx(1.5f));
    CHECK(reach(d, 0.0f, eye, glm::vec3(0.0f, 0.0f, 1.0f)) < 0.0f);             // back turned
    CHECK(reach(d, 0.0f, eye + glm::vec3(0.0f, 0.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f)) < 0.0f);   // too far
    // wide open, the leaf stands away on the far side - the doorway is still the door
    CHECK(reach(d, 1.0f, eye, glm::vec3(0.0f, 0.0f, -1.0f)) > 0.0f);
    // nose against it: no need to look
    CHECK(reach(d, 0.0f, glm::vec3(10.45f, 3.6f, 5.4f), glm::vec3(1.0f, 0.0f, 0.0f)) > 0.0f);
    // a storey above it
    CHECK(reach(d, 0.0f, eye + glm::vec3(0.0f, 4.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f)) < 0.0f);
}

TEST_CASE("door: over the wire, and a client's leaf follows the host's", "[door]") {
    State s; s.want = 1; s.open = 0.37f;
    uint8_t want = 0; float open = 0.0f;
    unpack(pack(s), want, open);
    CHECK(want == 1);
    CHECK(open == Approx(0.37f).margin(0.005f));
    s.want = 0; s.open = 1.0f;
    unpack(pack(s), want, open);
    CHECK(want == 0); CHECK(open == Approx(1.0f));
    // the host opens it; the client is told ten times a second and its leaf swings without steps
    const Def d = swing();
    State host, cl;
    use(d, host);
    float worst = 0.0f, last = 0.0f;
    uint8_t ev = 0;
    for (int f = 0; f < 120; ++f) {
        step(d, host, 1.0f / 60.0f, false, false);
        if (f % 6 == 0) unpack(pack(host), want, open);
        ev |= follow(d, cl, want, open, 1.0f / 60.0f);
        worst = std::max(worst, std::abs(cl.open - last));
        last = cl.open;
    }
    CHECK(cl.open == Approx(1.0f).margin(0.01f));
    CHECK(worst < 0.05f);
    CHECK((ev & kEvStart) != 0);
    CHECK((ev & kEvOpen) != 0);
    // told of a door that stands open already (it came into range): put there
    State late;
    follow(d, late, 1, 1.0f, 1.0f / 60.0f);
    CHECK(late.open == Approx(1.0f));
}

// A hangar's leaf (2026-12-04): 13 m wide, it slides 33 m out past the corner; it stands open at the start, is
// seen and told from far, stops a walker as one box where it stands, and is not shut on somebody in its line.
TEST_CASE("a hangar's sliding leaf", "[door]") {
    Def d;
    d.kind = Kind::Slide; d.flags = kStartsOpen | kNpcOpens;
    d.hinge = glm::vec3(100.0f, 0.0f, 50.0f); d.yaw = 0.0f;
    d.width = 13.333f; d.height = 10.85f; d.thick = 0.3f; d.travel = -32.667f; d.time = 20.4f;
    CHECK(big(d));
    CHECK(seen_from(d) == Approx(kSeenBig));
    Def small; CHECK_FALSE(big(small)); CHECK(seen_from(small) == Approx(kSeen));
    State s = initial(d);
    CHECK(s.want == 1); CHECK(s.open == Approx(1.0f));
    glm::vec3 a, b;
    leaf_line(d, s.open, a, b);
    CHECK(a.x == Approx(100.0f - 32.667f)); CHECK(b.x == Approx(100.0f - 32.667f + 13.333f));     // (stacked out past the corner)
    Box bx[kMaxBoxes];
    REQUIRE(boxes(d, s.open, bx, kMaxBoxes) == 1);
    CHECK(bx[0].hi.x < 100.0f + 0.3f);                                 // the doorway is free
    // the key: it runs shut in its time, and is one box across the doorway then
    CHECK(use(d, s) == Use::Shuts);
    for (int f = 0; f < int(21.0f * 60.0f); ++f) step(d, s, 1.0f / 60.0f, false, false);
    CHECK(s.open == Approx(0.0f));
    REQUIRE(boxes(d, s.open, bx, kMaxBoxes) == 1);
    CHECK(bx[0].lo.x == Approx(100.0f).margin(0.2f)); CHECK(bx[0].hi.x == Approx(113.333f).margin(0.2f));
    CHECK(bx[0].hi.y == Approx(10.85f));
    // somebody in its line: it does not close on him
    State t = initial(d);
    use(d, t);
    const glm::vec3 man(106.0f, 0.0f, 50.0f);
    CHECK(in_way(d, 0.5f, man, 0.35f));
    for (int f = 0; f < 600; ++f) step(d, t, 1.0f / 60.0f, in_way(d, t.open, man, 0.35f), false);
    CHECK(t.open == Approx(1.0f));
    // who stands at the leaf where it is parked may use it; from the far end of the doorway he may not
    CHECK(reach(d, 1.0f, glm::vec3(74.0f, 1.7f, 51.5f), glm::vec3(0.0f, 0.0f, -1.0f)) >= 0.0f);
    CHECK(reach(d, 1.0f, glm::vec3(140.0f, 1.7f, 51.5f), glm::vec3(0.0f, 0.0f, -1.0f)) < 0.0f);
}

// A pair of leaves (tools/doors/door_lib.py put_pair): both open away from the middle, and shut they meet.
TEST_CASE("a pair of sliding leaves parts in the middle", "[door]") {
    Def l, r;
    l.kind = r.kind = Kind::Slide; l.flags = r.flags = kAuto;
    l.hinge = r.hinge = glm::vec3(0.0f); l.yaw = 3.14159265f; r.yaw = 0.0f;
    l.width = r.width = 1.4f; l.travel = r.travel = 1.36f;
    glm::vec3 a, b;
    leaf_line(l, 0.0f, a, b); CHECK(b.x == Approx(-1.4f).margin(1e-3f));
    leaf_line(r, 0.0f, a, b); CHECK(b.x == Approx(1.4f).margin(1e-3f));
    leaf_line(l, 1.0f, a, b); CHECK(a.x == Approx(-1.36f).margin(1e-3f));
    leaf_line(r, 1.0f, a, b); CHECK(a.x == Approx(1.36f).margin(1e-3f));
    // it opens for somebody near and shuts behind him
    State s;
    for (int f = 0; f < 120; ++f) step(r, s, 1.0f / 60.0f, false, true);
    CHECK(s.open == Approx(1.0f));
    for (int f = 0; f < 300; ++f) step(r, s, 1.0f / 60.0f, false, false);
    CHECK(s.open == Approx(0.0f));
}
