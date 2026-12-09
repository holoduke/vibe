// The cage and beam maths of car damage (src/engine/car_damage.h).
#include "engine/car_damage.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <glm/geometric.hpp>

#include <cmath>
#include <vector>

using namespace vibe::car_damage;

namespace {
// A car-shaped cloud of points: a box 1.8 x 1.4 x 4.4 m, its corners and faces sampled.
std::vector<glm::vec3> body_points() {
    std::vector<glm::vec3> p;
    for (int i = 0; i <= 10; ++i) for (int j = 0; j <= 6; ++j) for (int k = 0; k <= 22; ++k) {
        const glm::vec3 q(-0.9f + 0.18f * float(i), 0.2f + 0.2333f * float(j), -2.2f + 0.2f * float(k));
        const bool face = i == 0 || i == 10 || j == 0 || j == 6 || k == 0 || k == 22;
        if (face) p.push_back(q);
    }
    return p;
}
Cage make() {
    const auto p = body_points();
    return build_cage(p.data(), p.size(), glm::vec3(-0.9f, 0.2f, -2.2f), glm::vec3(0.9f, 1.6f, 2.2f));
}
Pieces pieces() {
    Pieces pc;
    pc.has[kBumperF] = true; pc.c[kBumperF] = { 0.0f, 0.4f, -2.15f }; pc.h[kBumperF] = { 0.85f, 0.15f, 0.08f };
    pc.has[kMirrorL] = true; pc.c[kMirrorL] = { -1.0f, 1.0f, -0.6f }; pc.h[kMirrorL] = { 0.08f, 0.06f, 0.1f };
    return pc;
}
}  // namespace

TEST_CASE("the cage: 32 points, beams and triangles round the body", "[car_damage]") {
    const Cage c = make();
    REQUIRE(c.rest.size() == 32);
    REQUIRE(c.beams.size() == 8 * 6 + 7 * 16);
    REQUIRE(c.tris.size() == 7 * 8 + 4);
    for (const glm::vec3& q : c.rest) {            // on the body's own outline
        CHECK(std::abs(q.x) <= 0.9f + 1e-4f);
        CHECK(q.y >= 0.2f - 1e-4f); CHECK(q.y <= 1.6f + 1e-4f);
    }
    for (const Beam& b : c.beams) CHECK(b.rest == Catch::Approx(glm::distance(c.rest[b.a], c.rest[b.b])));
}

TEST_CASE("an undamaged car's skin is where it was built", "[car_damage]") {
    State s; s.reset(make());
    std::vector<Frame> rf, nf;
    frames(s.cage, true, rf); frames(s.cage, false, nf);
    for (const glm::vec3& p : body_points()) {
        const Bind b = bind_vertex(s.cage, rf, p);
        CHECK(b.w[0] + b.w[1] + b.w[2] == Catch::Approx(1.0f));
        glm::vec3 op, on; float scr = 1.0f;
        deform(s, rf, nf, b, p, glm::vec3(0.0f, 1.0f, 0.0f), op, on, scr);
        CHECK(glm::distance(op, p) < 1e-4f);
        CHECK(glm::distance(on, glm::vec3(0.0f, 1.0f, 0.0f)) < 1e-4f);
        CHECK(scr == 0.0f);
    }
}

TEST_CASE("the skin goes with the cage: moved whole, turned whole", "[car_damage]") {
    State s; s.reset(make());
    std::vector<Frame> rf, nf;
    frames(s.cage, true, rf);
    const glm::vec3 p(0.9f, 0.9f, 0.4f);
    const Bind b = bind_vertex(s.cage, rf, p);
    for (glm::vec3& q : s.cage.pos) q += glm::vec3(0.3f, -0.1f, 0.05f);
    frames(s.cage, false, nf);
    glm::vec3 op, on; float scr;
    deform(s, rf, nf, b, p, glm::vec3(1.0f, 0.0f, 0.0f), op, on, scr);
    CHECK(glm::distance(op, p + glm::vec3(0.3f, -0.1f, 0.05f)) < 1e-4f);
    // a quarter turn about y: the vertex and its normal turn with it
    for (size_t i = 0; i < s.cage.pos.size(); ++i) { const glm::vec3 r = s.cage.rest[i]; s.cage.pos[i] = glm::vec3(r.z, r.y, -r.x); }
    frames(s.cage, false, nf);
    deform(s, rf, nf, b, p, glm::vec3(1.0f, 0.0f, 0.0f), op, on, scr);
    CHECK(glm::distance(op, glm::vec3(p.z, p.y, -p.x)) < 1e-3f);
    CHECK(glm::distance(on, glm::vec3(0.0f, 0.0f, -1.0f)) < 1e-3f);
}

TEST_CASE("a blow dents the cage for good where it lands, and nowhere else", "[car_damage]") {
    State s; s.reset(make());
    const Cage built = s.cage;
    const glm::vec3 at(0.0f, 0.8f, -2.2f);                 // head on, the nose
    hit(s, pieces(), at, glm::vec3(0.0f, 0.0f, 1.0f), 14.0f, 0.0f);
    float nose = 0.0f, tail = 0.0f;
    for (size_t i = 0; i < 4; ++i) nose = std::max(nose, glm::distance(s.cage.pos[i], built.rest[i]));
    for (size_t i = 28; i < 32; ++i) tail = std::max(tail, glm::distance(s.cage.pos[i], built.rest[i]));
    CHECK(nose > 0.03f);                                   // the nose is pushed in ...
    CHECK(nose <= kMaxDisp + 1e-4f);
    CHECK(tail < 1e-5f);                                   // ... the tail is where it was
    for (size_t i = 0; i < 4; ++i) CHECK(s.cage.pos[i].z > built.rest[i].z - 1e-4f);      // (in, not out)
    // the dent is plastic: settled again with nothing pushing, it stays
    const std::vector<glm::vec3> after = s.cage.pos;
    settle(s.cage, at, 1.0f);
    for (size_t i = 0; i < after.size(); ++i) CHECK(glm::distance(after[i], s.cage.pos[i]) < 0.01f);
    // and some beam has a new rest length
    bool yielded = false;
    for (const Beam& b : s.cage.beams) yielded |= std::abs(b.rest - b.rest0) > 0.01f;
    CHECK(yielded);
}

TEST_CASE("a touch does not dent; a scrape scratches", "[car_damage]") {
    State s; s.reset(make());
    hit(s, pieces(), glm::vec3(0.9f, 0.8f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), 1.5f, 0.0f);
    CHECK(max_displacement(s.cage) < 1e-6f);
    hit(s, pieces(), glm::vec3(0.9f, 0.8f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), 0.2f, 9.0f);
    REQUIRE(!s.marks.empty());
    CHECK(s.marks.back().scratch > 0.3f);
    CHECK(max_displacement(s.cage) < 1e-6f);
    // the same scrape on: one mark, deeper, not a new one each time
    const size_t n = s.marks.size();
    for (int i = 0; i < 20; ++i) hit(s, pieces(), glm::vec3(0.9f, 0.8f, 0.02f * float(i)), glm::vec3(-1.0f, 0.0f, 0.0f), 0.2f, 9.0f);
    CHECK(s.marks.size() <= n + 1);
    CHECK(s.marks.size() <= size_t(kMaxMarks));
}

TEST_CASE("pieces lose hit points by the blows near them and come off", "[car_damage]") {
    State s; s.reset(make());
    const Pieces pc = pieces();
    // a mirror goes at a modest blow
    const uint16_t off = hit(s, pc, glm::vec3(-1.0f, 1.0f, -0.6f), glm::vec3(1.0f, 0.0f, 0.0f), 7.0f, 0.0f);
    CHECK((off & (1u << kMirrorL)) != 0);
    CHECK((s.lost & (1u << kMirrorL)) != 0);
    CHECK(s.hp[kBumperF] == piece_hp(kBumperF));           // the bumper is far from it
    // the bumper takes a few
    int blows = 0;
    while (!(s.lost & (1u << kBumperF)) && blows < 20) { hit(s, pc, glm::vec3(0.0f, 0.4f, -2.2f), glm::vec3(0.0f, 0.0f, 1.0f), 6.0f, 0.0f); ++blows; }
    CHECK(blows > 1);
    CHECK(blows < 20);
    CHECK(s.loose(kBumperF));
}

TEST_CASE("a crash bends the wheels' alignment only mildly", "[car_damage]") {
    State s; s.reset(make());
    const glm::vec3 wheel(-0.8f, 0.35f, -1.4f);
    CHECK(toe(s.cage, wheel) == 0.0f);
    for (int i = 0; i < 6; ++i) hit(s, pieces(), glm::vec3(-0.9f, 0.5f, -1.9f), glm::vec3(1.0f, 0.0f, 0.3f), 20.0f, 0.0f);
    const float t = toe(s.cage, wheel);
    CHECK(std::abs(t) > 0.0f);
    CHECK(std::abs(t) <= 0.035f + 1e-6f);
}

TEST_CASE("the wire carries a car's damage and nothing else", "[car_damage]") {
    State a; a.reset(make());
    hit(a, pieces(), glm::vec3(0.0f, 0.8f, -2.2f), glm::vec3(0.0f, 0.0f, 1.0f), 12.0f, 3.0f);
    hit(a, pieces(), glm::vec3(-1.0f, 1.0f, -0.6f), glm::vec3(1.0f, 0.0f, 0.0f), 8.0f, 0.0f);
    const std::vector<uint8_t> w = encode(a, 9);
    CHECK(w.size() < 400);
    State b; b.reset(make());
    uint8_t car = 0;
    REQUIRE(decode(w.data(), w.size(), car, b));
    CHECK(car == 9);
    CHECK(b.lost == a.lost);
    CHECK(b.gen == a.gen);
    REQUIRE(b.marks.size() == a.marks.size());
    for (size_t i = 0; i < a.cage.pos.size(); ++i) CHECK(glm::distance(a.cage.pos[i], b.cage.pos[i]) < 0.01f);
    for (size_t i = 0; i < a.marks.size(); ++i) {
        CHECK(glm::distance(a.marks[i].p, b.marks[i].p) < 0.02f);
        CHECK(std::abs(a.marks[i].scratch - b.marks[i].scratch) < 0.01f);
    }
    // damaged or cut short: refused
    CHECK(!decode(w.data(), w.size() - 1, car, b));
    std::vector<uint8_t> bad = w; bad[0] = 7;
    CHECK(!decode(bad.data(), bad.size(), car, b));
    State other; other.cage.rest.resize(12); other.cage.pos.resize(12);
    CHECK(!decode(w.data(), w.size(), car, other));
}

TEST_CASE("laser shots: scorch, a blown tyre, the engine bay heats up and the car blows up", "[car_damage]") {
    State s; s.reset(make());
    Pieces pc = pieces();
    pc.wheel_r = 0.34f;
    pc.wheel[0] = { -0.8f, 0.34f, -1.45f }; pc.wheel[1] = { 0.8f, 0.34f, -1.45f };
    pc.wheel[2] = { -0.8f, 0.34f, 1.45f }; pc.wheel[3] = { 0.8f, 0.34f, 1.45f };
    // the flank: a scorch, no bend of the cage, a little heat
    ShotOut o = shot(s, pc, { -0.9f, 0.9f, 0.2f }, { 1.0f, 0.0f, 0.0f });
    CHECK(o.tyre < 0); CHECK(!o.bay); CHECK(!o.blew_up);
    REQUIRE(s.marks.size() == 1);
    CHECK(s.marks[0].scratch > 0.3f);
    CHECK(max_displacement(s.cage) < 1e-6f);
    CHECK(s.burn == Catch::Approx(kShotBody));
    // the front left tyre
    o = shot(s, pc, { -0.9f, 0.40f, -1.45f }, { 1.0f, 0.0f, 0.0f });
    CHECK(o.tyre == 0);
    CHECK(s.flat == 1u);
    // the engine bay: it blows up within 1 / kShotBay shots, once
    int n = 0;
    while (!s.exploded && n < 30) { o = shot(s, pc, { 0.0f, 1.2f, -1.9f }, { 0.0f, -1.0f, 0.0f }); ++n; CHECK(o.bay); }
    CHECK(s.exploded);
    CHECK(n <= int(1.0f / kShotBay) + 1);
    CHECK(o.blew_up);
    CHECK((s.lost & (1u << kBumperF)));
    CHECK((s.lost & (1u << (kWheelBit + 0))));
    CHECK(s.windows == uint8_t((1u << kWindows) - 1u));
    CHECK(max_displacement(s.cage) > 0.05f);
    CHECK(explode(s, pc) == 0);                     // (once)
    // the wire carries it
    const std::vector<uint8_t> w = encode(s, 3);
    State b; b.reset(make());
    uint8_t car = 0;
    REQUIRE(decode(w.data(), w.size(), car, b));
    CHECK(b.exploded); CHECK(b.flat == s.flat); CHECK(b.burn == Catch::Approx(1.0f).margin(0.01f));
}

TEST_CASE("the pieces' rule finds bumpers, bonnet, mirrors and doors", "[car_damage]") {
    Shape s;
    s.lo = { -1.0f, 0.15f, -2.35f }; s.hi = { 1.0f, 1.45f, 2.5f }; s.hull_x = 0.93f;
    s.wheel[0] = { -0.8f, 0.34f, -1.45f }; s.wheel[1] = { 0.8f, 0.34f, -1.45f };
    s.wheel[2] = { -0.8f, 0.34f, 1.45f }; s.wheel[3] = { 0.8f, 0.34f, 1.45f };
    s.wheel_r = 0.34f; s.seat = { -0.37f, 1.0f, 0.03f }; s.steering_hub = { -0.37f, 0.85f, -0.4f };
    s.bonnet_y = 0.80f;
    CHECK(piece_of(s, { 0.0f, 0.35f, -2.25f }) == kBumperF);
    CHECK(piece_of(s, { 0.0f, 0.35f, 2.45f }) == kBumperR);
    CHECK(piece_of(s, { 0.0f, 0.78f, -1.4f }) == kBonnet);
    CHECK(piece_of(s, { -1.0f, 0.95f, -0.5f }) == kMirrorL);
    CHECK(piece_of(s, { 1.0f, 0.95f, -0.5f }) == kMirrorR);
    CHECK(piece_of(s, { -0.9f, 0.7f, 0.0f }) == kDoorL);
    CHECK(piece_of(s, { 0.0f, 1.4f, 0.3f }) == kFixed);   // the roof
    CHECK(piece_of(s, { 0.0f, 0.65f, -2.25f }) == kFixed); // the lamps over the bumper
}

// ---- what is behind a piece that came off (engine/car_inner_parts.h, 2026-12-09): a few real parts, never out of
// the car's outline - within the piece's bounds across and along the car, under a lid's lowest point, never past a
// bumper's face.
#include "engine/car_inner_parts.h"

TEST_CASE("inner parts: real parts behind each piece, none sticking out of the outline", "[car_damage]") {
    using namespace vibe;
    car_inner::In base;
    base.wheel[0] = { -0.78f, 0.33f, -1.35f }; base.wheel[1] = { 0.78f, 0.33f, -1.35f };
    base.wheel[2] = { -0.78f, 0.33f, 1.35f };  base.wheel[3] = { 0.78f, 0.33f, 1.35f };
    base.wheel_r = 0.33f; base.wheel_w = 0.21f;
    struct P { int piece; glm::vec3 lo, hi; };
    const P pieces[] = {
        { car_damage::kBumperF, { -0.90f, 0.18f, -2.35f }, { 0.90f, 0.55f, -2.05f } },
        { car_damage::kBumperR, { -0.90f, 0.20f,  2.05f }, { 0.90f, 0.58f,  2.35f } },
        { car_damage::kBonnet,  { -0.75f, 0.78f, -2.05f }, { 0.75f, 0.98f, -0.85f } },
        { car_damage::kBoot,    { -0.70f, 0.86f,  1.40f }, { 0.70f, 1.02f,  2.20f } },
        { car_damage::kWingL,   { -0.92f, 0.40f, -2.05f }, { -0.70f, 0.90f, -0.85f } },
        { car_damage::kWingR,   {  0.70f, 0.40f, -2.05f }, {  0.92f, 0.90f, -0.85f } },
        { car_damage::kDoorL,   { -0.93f, 0.35f, -0.80f }, { -0.86f, 1.05f,  0.30f } },
        { car_damage::kDoorR,   {  0.86f, 0.35f, -0.80f }, {  0.93f, 1.05f,  0.30f } },
    };
    for (const P& p : pieces) {
        INFO("piece " << car_damage::piece_name(p.piece));
        car_inner::In in = base; in.piece = p.piece; in.lo = p.lo; in.hi = p.hi;
        const car_inner::Mesh m = car_inner::build(in);
        REQUIRE(!m.empty());
        CHECK(m.idx.size() % 3 == 0);
        const bool lid = p.piece == car_damage::kBonnet || p.piece == car_damage::kBoot;
        const bool bumper = p.piece == car_damage::kBumperF || p.piece == car_damage::kBumperR;
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (const glm::vec3& q : m.p) { lo = glm::min(lo, q); hi = glm::max(hi, q); }
        CHECK(lo.x >= p.lo.x - 1e-4f);
        CHECK(hi.x <= p.hi.x + 1e-4f);
        CHECK(hi.y <= (lid ? p.lo.y : p.hi.y) + 1e-4f);
        if (bumper) {      // (into the body behind it at most a quarter metre; never past its face)
            if (p.piece == car_damage::kBumperF) { CHECK(lo.z >= p.lo.z - 1e-4f); CHECK(hi.z <= p.hi.z + 0.25f); }
            else { CHECK(hi.z <= p.hi.z + 1e-4f); CHECK(lo.z >= p.lo.z - 0.25f); }
        } else { CHECK(lo.z >= p.lo.z - 1e-4f); CHECK(hi.z <= p.hi.z + 1e-4f); }
        if (lid) CHECK(lo.y >= p.lo.y - 0.6f);      // (not down through the floor)
        for (const glm::vec3& nn : m.n) CHECK(std::abs(glm::length(nn) - 1.0f) < 1e-3f);
    }
    car_inner::In mirror = base; mirror.piece = car_damage::kMirrorL; mirror.lo = { -1.0f, 1.0f, -0.9f }; mirror.hi = { -0.9f, 1.1f, -0.8f };
    CHECK(car_inner::build(mirror).empty());
}
