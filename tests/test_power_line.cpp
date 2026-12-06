// Power lines as data (engine/power_line.h): the catenary, the level's file, where the rule stands the towers
// (spans no longer than the class's, out of the water and off the roads, on the higher ground, tall where a
// span would hang low), what lies nearby (the index), an aircraft against a wire. The files the game ships are
// read too: home's lines must parse and the models' table must hold every kind the placing asks for.
#include "engine/power_line.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;
using Catch::Approx;

namespace {
// the kinds as tools/power/make_pylons.py writes them, cut down to what the rules read
std::vector<power::KindDef> test_kinds() {
    std::istringstream in(
        "kind sus 46 5.4\natt -8 19.75 0\natt -10.5 27.75 0\natt -7.6 35.75 0\natt 8 19.75 0\natt 10.5 27.75 0\natt 7.6 35.75 0\nearth 0 46.1 0\nfoot -4.45 4.45 0.95\nbox -1 0 -1 1 46 1\n"
        "kind tall 58 6.5\natt -8 31.75 0\natt -10.5 39.75 0\natt -7.6 47.75 0\natt 8 31.75 0\natt 10.5 39.75 0\natt 7.6 47.75 0\nearth 0 58.1 0\n"
        "kind ang 46 6.2\natt -8.6 23.4 3.6\natt -11 31.4 3.6\natt -8.2 39.4 3.6\natt 8.6 23.4 3.6\natt 11 31.4 3.6\natt 8.2 39.4 3.6\nearth 0 46.1 0\n"
        "kind sub 13 17\nbox -17 -6 -15 17 0 15\nlight -14 9 -10.7\n"
        "kind sub_a 13 17\nat -9\natt -7.5 10 0\natt -5 10 0\natt -2.5 10 0\natt 2.5 10 0\natt 5 10 0\natt 7.5 10 0\nearth 0 13.6 0\n"
        "kind sub_b 13 17\nat 9\natt -7.5 10 0\natt -5 10 0\natt -2.5 10 0\natt 2.5 10 0\natt 5 10 0\natt 7.5 10 0\nearth 0 13.6 0\n");
    std::vector<power::KindDef> k;
    REQUIRE(power::parse_kinds(in, k));
    return k;
}
power::Ground flat_ground(float h = 50.0f) {
    power::Ground G;
    G.height = [h](float, float) { return h; };
    G.blocked = [](float, float, float) { return false; };
    return G;
}
power::Network placed(const char* text, const power::Ground& G) {
    std::istringstream in(text);
    power::File F; std::string err;
    REQUIRE(power::parse(in, F, &err));
    power::Network N;
    const std::vector<power::KindDef> kinds = test_kinds();
    for (size_t i = 0; i < F.lines.size(); ++i) power::place(F, i, kinds, G, nullptr, N);
    return N;
}
}  // namespace

TEST_CASE("power: a catenary passes through both its ends and hangs between them", "[power]") {
    const power::Catenary c({ 0.0f, 60.0f, 0.0f }, { 300.0f, 60.0f, 0.0f }, 1500.0f);
    CHECK(c.at(0.0f).y == Approx(60.0f).margin(1e-3));
    CHECK(c.at(1.0f).y == Approx(60.0f).margin(1e-3));
    // a level span: the sag is c (cosh(L / 2c) - 1), nearby L^2 / 8c
    CHECK(c.sag() == Approx(1500.0f * (std::cosh(0.1f) - 1.0f)).margin(0.02));
    CHECK(c.sag() == Approx(300.0f * 300.0f / (8.0f * 1500.0f)).epsilon(0.01));
    CHECK(c.at(0.5f).y == Approx(60.0f - c.sag()).margin(0.02));
    CHECK(c.lowest() == Approx(60.0f - c.sag()).margin(0.02));
    // symmetric, and monotone either side of the middle
    for (float t = 0.05f; t < 0.5f; t += 0.05f) {
        CHECK(c.at(t).y == Approx(c.at(1.0f - t).y).margin(1e-3));
        CHECK(c.at(t).y > c.at(t + 0.05f).y - 1e-4f);
    }
    // a slacker wire hangs lower
    CHECK(power::Catenary({ 0.0f, 60.0f, 0.0f }, { 300.0f, 60.0f, 0.0f }, 900.0f).sag() > c.sag() + 2.0f);
}

TEST_CASE("power: a catenary between ends at different heights", "[power]") {
    const power::Catenary c({ 10.0f, 40.0f, -20.0f }, { 250.0f, 95.0f, 160.0f }, 1500.0f);
    CHECK(glm::distance(c.at(0.0f), glm::vec3(10.0f, 40.0f, -20.0f)) < 2e-2f);
    CHECK(glm::distance(c.at(1.0f), glm::vec3(250.0f, 95.0f, 160.0f)) < 2e-2f);
    // under the chord everywhere between, never below the lower end on so steep a span
    for (float t = 0.1f; t < 1.0f; t += 0.1f) {
        CHECK(c.at(t).y < glm::mix(40.0f, 95.0f, t));
        CHECK(c.at(t).y >= 40.0f - 1e-3f);
    }
    CHECK(c.lowest() == Approx(40.0f).margin(1e-3));
    CHECK(c.sag() > 0.5f);
    // the same wire strung the other way round is the same curve
    const power::Catenary r({ 250.0f, 95.0f, 160.0f }, { 10.0f, 40.0f, -20.0f }, 1500.0f);
    for (float t = 0.0f; t <= 1.0f; t += 0.125f) CHECK(c.at(t).y == Approx(r.at(1.0f - t).y).margin(2e-2));
    // two points one above the other: no span, no trouble
    const power::Catenary z({ 0.0f, 10.0f, 0.0f }, { 0.0f, 20.0f, 0.0f }, 1500.0f);
    CHECK(std::isfinite(z.at(0.5f).y));
    CHECK(z.sag() == 0.0f);
}

TEST_CASE("power: the file - lines, substations, and a line that is not understood refuses it", "[power]") {
    std::istringstream ok("# a comment\nsubstation town 100 200 1\nline a trunk\n  p 0 0\n  balls\n  p 1000 0   # an angle\n  plain\n  cable\n  p 1500 0\n  sub town a\nline b branch\n gantry 5 6 1.57\n p 9 9\n");
    power::File F; std::string err;
    REQUIRE(power::parse(ok, F, &err));
    REQUIRE(F.lines.size() == 2);
    REQUIRE(F.subs.size() == 1);
    CHECK(F.lines[0].cls == power::Class::Trunk);
    CHECK(F.lines[1].cls == power::Class::Branch);
    REQUIRE(F.lines[0].nodes.size() == 4);
    CHECK(F.lines[0].nodes[0].balls_after);
    CHECK_FALSE(F.lines[0].nodes[1].balls_after);
    CHECK(F.lines[0].nodes[1].cable_after);
    CHECK(F.lines[0].nodes[3].kind == power::Node::Sub);
    CHECK(F.lines[0].nodes[3].sub == 0);
    CHECK(F.lines[1].nodes[0].kind == power::Node::Gantry);
    CHECK(F.lines[1].nodes[0].yaw == Approx(1.57f));

    for (const char* bad : { "line a trunk\n p 0 0\n", "p 0 0\n", "line a thick\n p 0 0\n p 1 1\n", "line a trunk\n p 0\n p 1 1\n", "line a trunk\n p 0 0\n sub nowhere a\n",
                             "line a trunk\n p 0 0\n pylon 3 3\n p 1 1\n", "substation s 1 2\n" }) {
        std::istringstream in(bad);
        power::File B;
        err.clear();
        CHECK_FALSE(power::parse(in, B, &err));
        CHECK(err.rfind("line ", 0) == 0);          // ("line <number>: ...")
        CHECK(B.lines.empty());                     // (nothing of a refused file is kept)
    }
}

TEST_CASE("power: towers along a line - spans within the class's, angle towers at the way points", "[power]") {
    const power::Network N = placed("line a trunk\n p 0 0\n p 2000 0\n p 2000 1500\n", flat_ground());
    REQUIRE(N.supports.size() >= 3);
    REQUIRE(N.spans.size() == N.supports.size() - 1);
    int ang = 0;
    for (const power::Support& s : N.supports) ang += s.kind == power::TowerKind::Ang;
    CHECK(ang == 3);
    const float limit = power::rule_of(power::Class::Trunk).span;
    for (const power::Span& sp : N.spans) {
        const float len = glm::distance(N.supports[sp.a].foot, N.supports[sp.b].foot);
        CHECK(len <= limit * 1.001f);
        CHECK(len >= limit * 0.45f);
    }
    // on level ground the towers stand evenly: 2000 m in six spans
    int on_first_leg = 0;
    for (const power::Support& s : N.supports) on_first_leg += std::abs(s.foot.z) < 1.0f && s.kind == power::TowerKind::Sus;
    CHECK(on_first_leg == 5);
    // the corner tower turns half way: its arms bisect the bend
    for (const power::Support& s : N.supports)
        if (s.kind == power::TowerKind::Ang && std::abs(s.foot.x - 2000.0f) < 1.0f && std::abs(s.foot.z) < 1.0f) {
            const glm::vec2 d = power::dir_of(s.yaw);
            CHECK(d.x == Approx(0.7071f).margin(1e-3));
            CHECK(d.y == Approx(0.7071f).margin(1e-3));
        }
    // every conductor's span is strung between a leaving and an arriving point 3 m or more over the ground
    for (const power::Span& sp : N.spans)
        for (int w = 0; w < 7; ++w) CHECK(power::Catenary(N.supports[sp.a].out[w], N.supports[sp.b].in[w], sp.c).lowest() > 50.0f + 3.0f);
    CHECK(N.short_clearance == 0);
    // a branch line's towers are the same ones, smaller, closer together
    const power::Network B = placed("line b branch\n p 0 0\n p 2000 0\n", flat_ground());
    CHECK(B.supports.size() > 9);
    CHECK(B.supports[1].scale == Approx(0.62f));
    CHECK(B.supports[1].out[6].y - 50.0f == Approx(46.1f * 0.62f).margin(0.01));
}

TEST_CASE("power: no tower in the water or on a road; the higher ground is taken", "[power]") {
    // a river 120 m wide across the line at x 640..760 (where an even spacing would stand a tower), a road at x 1330
    power::Ground G;
    G.height = [](float x, float) { return (x > 640.0f && x < 760.0f) ? 20.0f : 50.0f + 6.0f * std::exp(-(x - 870.0f) * (x - 870.0f) / 800.0f); };      // (and a knoll at x 870)
    G.blocked = [](float x, float, float r) { return (x > 640.0f - r && x < 760.0f + r) || std::abs(x - 1330.0f) < 8.0f + r; };
    const power::Network N = placed("line a trunk\n p 0 0\n p 2040 0\n", G);
    bool on_knoll = false;
    for (const power::Support& s : N.supports) {
        CHECK_FALSE((s.foot.x > 631.0f && s.foot.x < 769.0f));
        CHECK(std::abs(s.foot.x - 1330.0f) > 17.0f);
        CHECK(s.foot.y == Approx(G.height(s.foot.x, s.foot.z)));
        on_knoll = on_knoll || std::abs(s.foot.x - 870.0f) < 25.0f;
    }
    CHECK(on_knoll);       // (the knoll lies in the last third of a tower's reach: the tower stands on it, not 30 m on)
    CHECK(N.spans.size() >= 6);
    CHECK(N.spans.size() <= 8);
}

TEST_CASE("power: a span that would hang low gets tall towers; over a road more is asked", "[power]") {
    // a ridge 12 m high in the middle of a span: the wires would pass under it
    power::Ground G = flat_ground();
    G.height = [](float x, float) { return 50.0f + 12.0f * std::exp(-(x - 510.0f) * (x - 510.0f) / 1800.0f); };
    G.blocked = [](float x, float, float r) { return std::abs(x - 510.0f) < 60.0f + r; };      // (and no tower may stand on it: a place)
    const power::Network N = placed("line a trunk\n p 0 0\n p 2040 0\n", G);
    int tall = 0;
    for (const power::Support& s : N.supports) tall += s.kind == power::TowerKind::Tall;
    CHECK(tall >= 1);
    CHECK(tall <= 2);
    CHECK(N.short_clearance == 0);
    // ... while a ridge a tower MAY stand on gets a tower instead: nothing tall is needed
    power::Ground G2 = G;
    G2.blocked = [](float, float, float) { return false; };
    const power::Network N2 = placed("line a trunk\n p 0 0\n p 2040 0\n", G2);
    for (const power::Support& s : N2.supports) CHECK(s.kind != power::TowerKind::Tall);
    CHECK(N2.short_clearance == 0);
    bool on_ridge = false;
    for (const power::Support& s : N2.supports) on_ridge = on_ridge || std::abs(s.foot.x - 510.0f) < 45.0f;
    CHECK(on_ridge);
    for (const power::Span& sp : N.spans) CHECK(power::span_clearance(N.supports[sp.a], N.supports[sp.b], sp.c, G) >= power::rule_of(power::Class::Trunk).clearance);
    // level ground needs none - until a road asks for 4 m more than a slack span gives
    const power::Network L = placed("line a trunk\n p 0 0\n p 2040 0\n", flat_ground());
    for (const power::Support& s : L.supports) CHECK(s.kind != power::TowerKind::Tall);
    power::Ground Rd = flat_ground();
    float spare = 0.0f;
    for (const power::Span& sp : L.spans)
        if ((L.supports[sp.a].foot.x - 510.0f) * (L.supports[sp.b].foot.x - 510.0f) < 0.0f) spare = power::span_clearance(L.supports[sp.a], L.supports[sp.b], sp.c, Rd) - power::rule_of(power::Class::Trunk).clearance;
    REQUIRE(spare > 0.0f);
    Rd.extra = [spare](float x, float) { return std::abs(x - 510.0f) < 8.0f ? spare + 1.0f : 0.0f; };
    const power::Network Rn = placed("line a trunk\n p 0 0\n p 2040 0\n", Rd);
    // (a nearer tower or a tall one: either way the span over the road clears it by what was asked)
    CHECK(Rn.short_clearance == 0);
    CHECK(Rn.supports.size() >= L.supports.size());
    for (const power::Span& sp : Rn.spans) CHECK(power::span_clearance(Rn.supports[sp.a], Rn.supports[sp.b], sp.c, Rd) >= power::rule_of(power::Class::Trunk).clearance);
}

TEST_CASE("power: a cable leg has no towers and no span; a substation's gantry ends the line", "[power]") {
    const power::Network N = placed("substation town 3000 0 3\nline a branch\n p 0 0\n p 400 0\n cable\n p 1400 0\n p 1800 0\n sub town a\n", flat_ground());
    for (const power::Support& s : N.supports) CHECK_FALSE((s.foot.x > 401.0f && s.foot.x < 1399.0f));
    int terminals = 0;
    for (const power::Support& s : N.supports) terminals += s.kind == power::TowerKind::Ang && (std::abs(s.foot.x - 400.0f) < 1.0f || std::abs(s.foot.x - 1400.0f) < 1.0f);
    CHECK(terminals == 2);       // (a tension tower at each end of the buried leg)
    for (const power::Span& sp : N.spans) {
        const float xa = N.supports[sp.a].foot.x, xb = N.supports[sp.b].foot.x;
        CHECK_FALSE((std::min(xa, xb) < 401.0f && std::max(xa, xb) > 1399.0f));
    }
    // the yard looks west (3 quarter turns): its side a - where the line from the west ends - is its west gantry
    const power::Support* gp = nullptr; const power::Support* tp = nullptr;
    for (const power::Span& sp : N.spans) if (N.supports[sp.b].kind == power::TowerKind::SubGantry) { gp = &N.supports[sp.b]; tp = &N.supports[sp.a]; }
    REQUIRE(gp != nullptr);
    const power::Support &g = *gp, &t = *tp;
    CHECK(g.foot.x == Approx(3000.0f - 9.0f).margin(0.01));
    CHECK(g.in[0].y == Approx(60.0f).margin(0.01));
    // the phases keep their sides through the yard: the tower's right-hand conductors end on the gantry's right-hand strings
    for (int w = 0; w < 6; ++w) CHECK((t.out[w].z - t.foot.z) * (g.in[w].z - g.foot.z) > 0.0f);
}

TEST_CASE("power: what lies nearby - the index gives a far line's spans to nobody, a nearby one's once", "[power]") {
    // a line 100 km long: 300 spans or so
    const power::Network N = placed("line a trunk\n p 0 0\n p 100000 0\n", flat_ground());
    REQUIRE(N.spans.size() > 290);
    power::Index I; I.build(N, 512.0f);
    std::vector<uint32_t> nearby;
    I.spans_near(50000.0f, 30.0f, 600.0f, nearby);
    CHECK(nearby.size() >= 3);
    CHECK(nearby.size() <= 8);
    for (size_t i = 1; i < nearby.size(); ++i) CHECK(nearby[i] > nearby[i - 1]);       // (each once)
    for (uint32_t si : nearby) CHECK(std::abs(N.supports[N.spans[si].a].foot.x - 50000.0f) < 600.0f + 512.0f + 400.0f);
    I.spans_near(50000.0f, 5000.0f, 600.0f, nearby);
    CHECK(nearby.empty());
    // every span is found from its own middle
    for (size_t i = 0; i < N.spans.size(); i += 17) {
        const glm::vec3 m = 0.5f * (N.supports[N.spans[i].a].foot + N.supports[N.spans[i].b].foot);
        I.spans_near(m.x, m.z, 10.0f, nearby);
        CHECK(std::find(nearby.begin(), nearby.end(), uint32_t(i)) != nearby.end());
    }
}

TEST_CASE("power: an aircraft against the wires", "[power]") {
    const power::Network N = placed("line a trunk\n p 0 0\n p 2040 0\n", flat_ground());
    const power::Span& sp = N.spans[2];
    const power::Catenary c(N.supports[sp.a].out[1], N.supports[sp.b].in[1], sp.c);
    const glm::vec3 mid = c.at(0.5f);
    CHECK(power::span_hit(N, sp, mid, 3.0f));                                    // on a conductor
    CHECK(power::span_hit(N, sp, mid + glm::vec3(0.0f, 2.0f, 0.0f), 3.0f));      // a wing's reach from it
    CHECK_FALSE(power::span_hit(N, sp, mid + glm::vec3(0.0f, -14.0f, 0.0f), 3.0f));      // under the lowest conductor: flown under
    CHECK_FALSE(power::span_hit(N, sp, mid + glm::vec3(0.0f, 40.0f, 0.0f), 3.0f));       // over the earth wire
    CHECK_FALSE(power::span_hit(N, sp, mid + glm::vec3(0.0f, 0.0f, 60.0f), 3.0f));       // beside the line
    // the earth wire on top is a wire too
    const power::Catenary e(N.supports[sp.a].out[6], N.supports[sp.b].in[6], sp.c_earth);
    CHECK(power::span_hit(N, sp, e.at(0.3f), 1.0f));
}

TEST_CASE("power: home's lines and the models' table", "[power]") {
    std::ifstream in(VIBE_SOURCE_DIR "/assets/world/home.powerlines");
    REQUIRE(in.good());
    power::File F; std::string err;
    REQUIRE(power::parse(in, F, &err));
    CHECK(F.lines.size() >= 2);
    CHECK(F.subs.size() >= 2);
    // out of the home tile (its ground is a stored grid the placing does not read)
    for (const power::LineDef& l : F.lines)
        for (const power::Node& n : l.nodes) if (n.kind != power::Node::Sub) CHECK((std::abs(n.p.x) > 1020.0f || std::abs(n.p.y) > 1020.0f));
    std::ifstream kd(VIBE_SOURCE_DIR "/assets/power/pylons.def");
    REQUIRE(kd.good());
    std::vector<power::KindDef> kinds;
    REQUIRE(power::parse_kinds(kd, kinds));
    for (const char* nm : { "sus", "tall", "ang", "sub", "sub_a", "sub_b" }) {
        const power::KindDef* k = nullptr;
        for (const power::KindDef& q : kinds) if (q.name == nm) k = &q;
        REQUIRE(k != nullptr);
        if (std::string(nm) != "sub") { CHECK(k->n_att == 6); CHECK(k->earth.y > k->att[2].y); }
        if (std::string(nm) == "sus" || std::string(nm) == "tall" || std::string(nm) == "ang") { CHECK(k->feet.size() == 4); CHECK(k->boxes.size() >= 8); }
    }
    // home's lines stand on a made-up plain: every line gets towers, every span a wire run under 430 m
    power::Network N;
    const power::Ground G = flat_ground();
    auto gantry = [](const power::Node& n, power::Support& s) { for (int i = 0; i < 7; ++i) s.in[i] = s.out[i] = glm::vec3(n.p.x, 66.0f, n.p.y); return true; };
    for (size_t i = 0; i < F.lines.size(); ++i) power::place(F, i, kinds, G, gantry, N);
    CHECK(N.supports.size() > 20);
    for (const power::Span& sp : N.spans) CHECK(glm::distance(N.supports[sp.a].foot, N.supports[sp.b].foot) < 430.0f);
}
