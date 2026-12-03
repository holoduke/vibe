#include "engine/road_signs.h"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>

using namespace vibe;
using namespace vibe::road_signs;

namespace {
// A straight road from a to b, points 10 m apart, level at y.
Road line(const char* name, glm::vec2 a, glm::vec2 b, float k = 1.0f, int oneway = 0) {
    Road r; r.name = name; r.k = k; r.oneway = oneway;
    const float len = glm::distance(a, b);
    const int n = int(len / 10.0f);
    for (int i = 0; i <= n; ++i) { const glm::vec2 p = glm::mix(a, b, float(i) / float(n)); r.p.push_back(glm::vec3(p.x, 50.0f, p.y)); }
    return r;
}
// A main road west to east along z = 0 (4 km), a side road leaving it northward at x = 2000 to a mine 800 m off,
// an airfield beside the main road at x = 3000 (200 m south of it).
Input country() {
    Input in;
    in.roads.push_back(line("main", { 0.0f, 0.0f }, { 4000.0f, 0.0f }));
    in.roads.push_back(line("mine_road", { 2000.0f, -7.0f }, { 2000.0f, -807.0f }, 0.47f));
    in.place = [](std::string_view id, glm::vec2& at) {
        if (id == "mine") { at = { 2000.0f, -807.0f }; return true; }
        if (id == "airfield") { at = { 3000.0f, 200.0f }; return true; }
        return false;
    };
    return in;
}
const char* kRules =
    "road main speed 80\n"
    "road mine_road speed 30 mouth stop\n"
    "dest mine place mine \"Mine\"\n"
    "dest airfield place airfield \"Airfield\" advance 500\n"
    "ahead aircraft place airfield 600\n"
    "enter unpaved mine_road 40 \"Unpaved road\"\n"
    "end deadend mine_road 60\n";
std::vector<const Sign*> of(const std::vector<Sign>& v, Kind k, int road = -1, int dir = 0) {
    std::vector<const Sign*> o;
    for (const Sign& s : v) if (s.kind == k && (road < 0 || s.road == road) && (dir == 0 || s.dir == dir)) o.push_back(&s);
    return o;
}
const Row* row(const Sign& s, const char* text) { for (const Row& r : s.rows) if (r.text == text) return &r; return nullptr; }
}  // namespace

TEST_CASE("signs: the file is read, its mistakes named with their line", "[signs]") {
    Rules R; std::string err;
    REQUIRE(parse(kRules, R, &err));
    REQUIRE(R.roads.size() == 2);
    REQUIRE(R.roads[1].mouth == 1);
    REQUIRE(R.dests.size() == 2);
    REQUIRE(R.dests[1].label == "Airfield");
    REQUIRE(R.dests[1].advance == 500.0f);
    REQUIRE(R.edges.size() == 2);
    REQUIRE(R.edges[0].plate == "Unpaved road");
    REQUIRE_FALSE(parse("road main speed 80\nsigns everywhere\n", R, &err));
    REQUIRE(err.find("line 2") != std::string::npos);
    REQUIRE_FALSE(parse("ahead nonsense place x 100\n", R, &err));
}

TEST_CASE("signs: a distance as a sign gives it", "[signs]") {
    REQUIRE(fmt_dist(20.0f) == "50 m");
    REQUIRE(fmt_dist(480.0f) == "500 m");
    REQUIRE(fmt_dist(940.0f) == "950 m");
    REQUIRE(fmt_dist(1000.0f) == "1 km");
    REQUIRE(fmt_dist(2340.0f) == "2.3 km");
    REQUIRE(fmt_dist(12400.0f) == "12 km");
}

TEST_CASE("signs: the roads are one graph - a side road joins, a ring is gone round the short way, a ramp is one-way", "[signs]") {
    Input in = country();
    Net N; N.build(in.roads);
    REQUIRE(N.joins.size() == 1);
    REQUIRE(N.joins[0].r == 1);
    REQUIRE(N.joins[0].m == 0);
    REQUIRE(N.joins[0].gap == 7.0f);
    // from the main road's point at x = 1700 to the mine: 300 m on, 7 m across, 800 m up the side road
    const std::vector<float> d = N.to(N.vid(1, N.n(1) - 1));
    REQUIRE(std::abs(d[size_t(N.vid(0, 170))] - 1107.0f) < 1.0f);
    // a ring of 1200 m round: from a quarter to three quarters is 600 m either way, to seven eighths 450 m the short way
    std::vector<Road> ring(1);
    ring[0].name = "ring";
    for (int i = 0; i < 120; ++i) { const float a = 6.2831853f * float(i) / 120.0f; ring[0].p.push_back(glm::vec3(191.0f * std::cos(a), 0.0f, 191.0f * std::sin(a))); }
    Net G; G.build(ring);
    REQUIRE(G.ring[0]);
    const std::vector<float> dr = G.to(G.vid(0, 105));
    REQUIRE(std::abs(dr[size_t(G.vid(0, 30))] - 450.0f) < 6.0f);
    REQUIRE(G.step(0, 118, 1, 25.0f) == 1);
    // a ramp that leaves the main road at x = 1000 and ends on a second road: driven only its own way
    std::vector<Road> rs;
    rs.push_back(line("main", { 0.0f, 0.0f }, { 2000.0f, 0.0f }));
    rs.push_back(line("south", { 1300.0f, 300.0f }, { 1300.0f, 2000.0f }));
    rs.push_back(line("ramp", { 1000.0f, 8.0f }, { 1300.0f, 290.0f }, 0.6f, 1));
    Net M; M.build(rs);
    const std::vector<float> ds = M.to(M.vid(1, M.n(1) - 1));
    REQUIRE(ds[size_t(M.vid(0, 50))] < 3000.0f);             // main -> ramp -> south
    const std::vector<float> dm = M.to(M.vid(0, 0));
    REQUIRE(dm[size_t(M.vid(1, 100))] > 1e29f);             // not back up the ramp
}

TEST_CASE("signs: before a turn - the right side, facing the traffic, the real distance, the arrow", "[signs]") {
    Rules R; REQUIRE(parse(kRules, R));
    const Input in = country();
    std::string log;
    const std::vector<Sign> S = generate(R, in, &log);
    INFO(log);
    // eastbound (along the points): the mine road leaves to the LEFT (north); the board 300 m before it
    const Sign* east = nullptr; const Sign* west = nullptr;
    for (const Sign* s : of(S, Kind::Direction, 0, 1)) if (row(*s, "Mine")) east = s;
    for (const Sign* s : of(S, Kind::Direction, 0, -1)) if (row(*s, "Mine")) west = s;
    REQUIRE(east); REQUIRE(west);
    REQUIRE(std::abs(east->foot.x - 1700.0f) < 60.0f);
    REQUIRE(east->foot.z > 5.5f + 1.0f);                      // south of the road: the right of who drives east
    REQUIRE(east->foot.z < 12.0f);
    REQUIRE(east->face.x < -0.99f);                           // it looks west, at who comes
    REQUIRE(row(*east, "Mine")->arrow == 2);
    const float to_mine = (2000.0f - east->foot.x) + 7.0f + 800.0f;
    REQUIRE(row(*east, "Mine")->dist == fmt_dist(to_mine));
    REQUIRE(west->foot.z < -6.5f);                            // north of the road for who drives west
    REQUIRE(west->face.x > 0.99f);
    REQUIRE(row(*west, "Mine")->arrow == 3);
    // what lies straight on is on the board too: eastbound the airfield, with its distance (to its entrance, then 200 m)
    REQUIRE(row(*east, "Airfield"));
    REQUIRE(row(*east, "Airfield")->arrow == 1);
    REQUIRE(row(*east, "Airfield")->dist == fmt_dist((3000.0f - east->foot.x) + 200.0f));
    REQUIRE_FALSE(row(*west, "Airfield"));                    // (behind who drives west there)
    // the airfield's own board stands 500 m before its entrance (`advance`), and points right for who drives east
    const Sign* af = nullptr;
    for (const Sign* s : of(S, Kind::Direction, 0, 1)) if (row(*s, "Airfield") && row(*s, "Airfield")->arrow == 3) af = s;
    REQUIRE(af);
    REQUIRE(std::abs(af->foot.x - 2500.0f) < 60.0f);
    REQUIRE(row(*af, "Airfield")->dist == fmt_dist((3000.0f - af->foot.x) + 200.0f));
    // a fingerpost at each turn, and past it the board of what comes next
    REQUIRE(of(S, Kind::Turn, 0).size() == 4);
    bool confirm = false;
    for (const Sign* s : of(S, Kind::Confirm, 0, 1)) confirm = confirm || (row(*s, "Airfield") && s->foot.x > 2100.0f && s->foot.x < 2400.0f);
    REQUIRE(confirm);
}

TEST_CASE("signs: at a mouth, on entering a road, at its end", "[signs]") {
    Rules R; REQUIRE(parse(kRules, R));
    const Input in = country();
    const std::vector<Sign> S = generate(R, in);
    // the mine road meets the main road: a stop sign, on the right of who drives up to it (south: +z), facing him
    const auto stop = of(S, Kind::Stop);
    REQUIRE(stop.size() == 1);
    REQUIRE(stop[0]->road == 1);
    REQUIRE(stop[0]->foot.x < 2000.0f - 2.5f);                // driving south, the right is west
    REQUIRE(stop[0]->foot.z < -5.5f - 1.0f);                  // off the main road's paving
    REQUIRE(stop[0]->foot.z > -20.0f);
    REQUIRE(stop[0]->face.y < -0.99f);                        // it looks north, up the side road
    REQUIRE(of(S, Kind::GiveWay).empty());
    // limits: the side road's on entering it, the main road's past the junction both ways
    const auto sp1 = of(S, Kind::Speed, 1);
    REQUIRE(sp1.size() == 1);
    REQUIRE(sp1[0]->value == 30);
    REQUIRE(sp1[0]->face.y > 0.99f);                          // for who has just turned in (driving north)
    REQUIRE(of(S, Kind::Speed, 0, 1).size() >= 1);
    for (const Sign* s : of(S, Kind::Speed, 0)) REQUIRE(s->value == 80);
    // `enter`: unpaved, for who drives in; `end`: a dead end before the mine
    const auto un = of(S, Kind::Unpaved);
    REQUIRE(un.size() == 1);
    REQUIRE(un[0]->plate == "Unpaved road");
    REQUIRE(un[0]->dir == 1);
    const auto de = of(S, Kind::DeadEnd);
    REQUIRE(de.size() == 1);
    REQUIRE(de[0]->foot.z < -700.0f);
    // `ahead`: low-flying aircraft 600 m before the airfield, both ways
    REQUIRE(of(S, Kind::Aircraft).size() == 2);
    for (const Sign* s : of(S, Kind::Aircraft)) REQUIRE(std::abs(std::abs(s->foot.x - 3000.0f) - 600.0f) < 60.0f);
}

TEST_CASE("signs: never in a junction, on a bridge, on another road's paving or in a bus bay; never on top of each other", "[signs]") {
    Rules R; REQUIRE(parse(std::string(kRules) + "ahead bus points bus_stop 150\nahead warning at 1100 0 50\n", R));
    Input in = country();
    in.points["bus_stop"] = { { 1500.0f, 0.0f } };
    in.on_span = [](int road, int i) { return road == 0 && i > 100 && i < 110; };      // a bridge
    in.keep_clear.push_back(glm::vec3(3400.0f, 0.0f, 30.0f));
    const std::vector<Sign> S = generate(R, in);
    REQUIRE(of(S, Kind::Bus).size() == 2);
    // (the warning for who drives east would stand at 1050 m, on the bridge: it stands before it)
    const auto warn = of(S, Kind::Warning, 0, 1);
    REQUIRE(warn.size() == 1);
    REQUIRE(warn[0]->foot.x <= 1000.0f);
    for (const Sign& s : S) {
        if (s.road != 0) continue;
        INFO(kind_name(s.kind) << " at " << s.foot.x);
        REQUIRE_FALSE((s.foot.x > 1000.0f && s.foot.x < 1100.0f));                       // the bridge
        REQUIRE(std::abs(s.foot.x - 2000.0f) >= 5.5f * 0.47f + 10.0f - 5.0f);            // the junction
        REQUIRE(std::abs(s.foot.x - 1500.0f) >= 26.0f - 5.0f);                           // the bus bay
        REQUIRE(glm::distance(glm::vec2(s.foot.x, s.foot.z), glm::vec2(3400.0f, 0.0f)) >= 30.0f);
    }
    for (size_t a = 0; a < S.size(); ++a)
        for (size_t b = a + 1; b < S.size(); ++b) {
            if (S[a].road != S[b].road || S[a].dir != S[b].dir || S[a].road < 0) continue;
            INFO(kind_name(S[a].kind) << " and " << kind_name(S[b].kind) << " at " << S[a].foot.x << ", " << S[a].foot.z);
            REQUIRE(glm::distance(S[a].foot, S[b].foot) >= 17.0f);
        }
    // every sign of a road stands off its paving, on the right of its traffic, and faces it
    Net N; N.build(in.roads);
    for (const Sign& s : S) {
        if (s.road < 0) continue;
        const glm::vec2 t = N.tangent(s.road, s.at) * float(s.dir), off = glm::vec2(s.foot.x, s.foot.z) - N.pt(s.road, s.at);
        REQUIRE(glm::dot(off, glm::vec2(-t.y, t.x)) > 5.5f * s.k + 1.0f);
        REQUIRE(glm::dot(s.face, t) < -0.99f);
    }
}

TEST_CASE("signs: a bend is warned of from the line's curvature, the right way round for each traffic", "[signs]") {
    // 600 m east, a quarter circle of 120 m radius to the south, 600 m south
    Input in;
    Road r; r.name = "main";
    for (int i = 0; i <= 60; ++i) r.p.push_back(glm::vec3(10.0f * float(i), 0.0f, 0.0f));
    for (int i = 1; i <= 18; ++i) { const float a = glm::radians(5.0f * float(i)); r.p.push_back(glm::vec3(600.0f + 120.0f * std::sin(a), 0.0f, 120.0f - 120.0f * std::cos(a))); }
    for (int i = 1; i <= 60; ++i) r.p.push_back(glm::vec3(720.0f, 0.0f, 120.0f + 10.0f * float(i)));
    in.roads.push_back(r);
    Rules R; REQUIRE(parse("road main bends 250\n", R));
    const std::vector<Sign> S = generate(R, in);
    REQUIRE(of(S, Kind::BendRight, 0, 1).size() == 1);        // east then south: a right-hand bend
    REQUIRE(of(S, Kind::BendLeft, 0, -1).size() == 1);        // north then west: a left-hand one
    REQUIRE(of(S, Kind::BendRight, 0, 1)[0]->foot.x < 520.0f);
    REQUIRE(of(S, Kind::BendLeft, 0, -1)[0]->foot.z > 200.0f);
    REQUIRE(S.size() == 2);
}

TEST_CASE("signs: a cutting gets its falling-rocks sign from the land beside the road", "[signs]") {
    Input in = country();
    in.land = [](float x, float) { return (x > 600.0f && x < 900.0f) ? 62.0f : 50.0f; };      // 12 m banks for 300 m
    Rules R; REQUIRE(parse("rocks 6 60\n", R));
    const std::vector<Sign> S = generate(R, in);
    const auto e = of(S, Kind::Rocks, 0, 1), w = of(S, Kind::Rocks, 0, -1);
    REQUIRE(e.size() == 1); REQUIRE(w.size() == 1);
    REQUIRE(e[0]->foot.x < 600.0f); REQUIRE(e[0]->foot.x > 400.0f);
    REQUIRE(w[0]->foot.x > 900.0f);
    REQUIRE(e[0]->plate == "300 m");
}

TEST_CASE("signs: home's own file is read", "[signs]") {
    std::ifstream f(std::string(VIBE_SOURCE_DIR) + "/assets/world/home.signs");
    REQUIRE(f.good());
    std::stringstream ss; ss << f.rdbuf();
    Rules R; std::string err;
    INFO(err);
    REQUIRE(parse(ss.str(), R, &err));
    REQUIRE(R.dests.size() >= 6);
    REQUIRE(R.def.speed > 0);
}

// ---------------------------------------------------------------- the bus line's places (npc.cpp "THE BUS")
#include "npc/npc.h"

TEST_CASE("bus: a line of three places - a stop either side at each, and riders get out at every one of them", "[bus][signs]") {
    npc::Road road;
    road.length = 3000.0f;
    const float R = 3000.0f / 6.2831853f;
    road.at = [R](float s, glm::vec3& pos, glm::vec2& dir) {
        const float a = s / R;
        pos = glm::vec3(R * std::sin(a), 0.0f, -R * std::cos(a));
        dir = glm::vec2(std::cos(a), std::sin(a));
        return true;
    };
    npc::World w;
    w.set_road(road);
    std::vector<glm::vec3> hints, dests;
    for (int k = 0; k < 3; ++k) {
        const float a = 6.2831853f * float(k) / 3.0f;
        hints.push_back(glm::vec3(R * std::sin(a), 0.0f, -R * std::cos(a)));
        dests.push_back(glm::vec3((R + 30.0f) * std::sin(a), 0.0f, -(R + 30.0f) * std::cos(a)));
    }
    w.set_bus(hints, dests, 2);
    w.populate(11);
    glm::vec3 kerb; float yaw = 0.0f;
    for (int i = 0; i < 6; ++i) REQUIRE(w.bus_stop(i, kerb, yaw));
    REQUIRE_FALSE(w.bus_stop(6, kerb, yaw));
    // twenty minutes: at every place somebody has come to where its riders go (they began at their stops, by the road)
    bool seen[3] = { false, false, false };
    for (int step = 0; step < 20 * 60 * 20; ++step) {
        w.update(0.05f);
        if (step % 20) continue;
        for (const npc::View& v : w.state())
            if (v.kind == npc::Kind::Person && !v.hidden)
                for (int k = 0; k < 3; ++k) seen[k] = seen[k] || glm::distance(v.pos, dests[size_t(k)]) < 9.0f;
    }
    REQUIRE(w.sane());
    REQUIRE(seen[0]); REQUIRE(seen[1]); REQUIRE(seen[2]);
}
