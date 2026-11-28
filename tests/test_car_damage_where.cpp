// DAMAGE WHERE THE BLOW LANDS (2026-11-27, late: "only doors fall off"; src/engine/car_damage.h).
// A saloon-shaped body - a bonnet at 0.95 m ahead of the windscreen (z -0.8), a cabin to 1.6 m, a boot deck at
// 1.0 m - cut into its pieces by the game's own rule (piece_of), each piece's box from its own points.
#include "engine/car_damage.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <cmath>
#include <initializer_list>
#include <vector>

using namespace vibe::car_damage;

namespace {
float profile(float z) { return z < -0.8f ? 0.95f : z > 1.4f ? 1.0f : 1.6f; }
std::vector<glm::vec3> saloon_points() {
    std::vector<glm::vec3> p;
    for (int k = 0; k <= 44; ++k) {
        const float z = -2.2f + 0.1f * float(k), top = profile(z);
        for (int i = 0; i <= 18; ++i) p.push_back({ -0.9f + 0.1f * float(i), top, z });              // the top
        for (float y = 0.2f; y <= top + 1e-4f; y += 0.1f) { p.push_back({ -0.9f, y, z }); p.push_back({ 0.9f, y, z }); }      // the sides
        if (k == 0 || k == 44)                                                                          // the ends
            for (int i = 1; i < 18; ++i) for (float y = 0.2f; y <= top + 1e-4f; y += 0.1f) p.push_back({ -0.9f + 0.1f * float(i), y, z });
    }
    return p;
}
Shape saloon_shape() {
    Shape s;
    s.lo = { -0.9f, 0.2f, -2.2f }; s.hi = { 0.9f, 1.6f, 2.2f }; s.hull_x = 0.9f;
    s.wheel[0] = { -0.78f, 0.34f, -1.4f }; s.wheel[1] = { 0.78f, 0.34f, -1.4f };
    s.wheel[2] = { -0.78f, 0.34f, 1.4f }; s.wheel[3] = { 0.78f, 0.34f, 1.4f };
    s.wheel_r = 0.33f; s.seat = { -0.37f, 1.15f, 0.1f }; s.steering_hub = { -0.37f, 0.95f, -0.35f };
    const auto p = saloon_points();
    s.bonnet_y = bonnet_top(s, p.data(), p.size());
    s.boot = 1; s.boot_y = boot_top(s, p.data(), p.size());
    return s;
}
Pieces saloon_pieces(const Shape& s) {
    Pieces pc;
    glm::vec3 lo[kPieces], hi[kPieces];
    for (int k = 0; k < kPieces; ++k) { lo[k] = glm::vec3(1e9f); hi[k] = glm::vec3(-1e9f); }
    for (const glm::vec3& q : saloon_points()) { const int k = piece_of(s, q); lo[k] = glm::min(lo[k], q); hi[k] = glm::max(hi[k], q); }
    for (int k = 1; k < kPieces; ++k)
        if (lo[k].x <= hi[k].x) { pc.has[k] = true; pc.c[k] = 0.5f * (lo[k] + hi[k]); pc.h[k] = glm::max(0.5f * (hi[k] - lo[k]), glm::vec3(0.02f)); }
    return pc;
}
State saloon_state() {
    const auto p = saloon_points();
    State s; s.reset(build_cage(p.data(), p.size(), glm::vec3(-0.9f, 0.2f, -2.2f), glm::vec3(0.9f, 1.6f, 2.2f)));
    return s;
}
// the z of the cage point that moved most
float z_most(const State& s) {
    float most = -1.0f, z = 0.0f;
    for (size_t i = 0; i < s.cage.pos.size(); ++i) {
        const float d = glm::distance(s.cage.pos[i], s.cage.rest[i]);
        if (d > most) { most = d; z = s.cage.rest[i].z; }
    }
    return z;
}
// degrees between the cage's movement (summed over its points) and `dir`
float angle_to(const State& s, glm::vec3 dir) {
    glm::vec3 sum(0.0f);
    for (size_t i = 0; i < s.cage.pos.size(); ++i) sum += s.cage.pos[i] - s.cage.rest[i];
    if (glm::length(sum) < 1e-6f) return 180.0f;
    return glm::degrees(std::acos(glm::clamp(glm::dot(glm::normalize(sum), glm::normalize(dir)), -1.0f, 1.0f)));
}
bool untouched(const State& s, std::initializer_list<int> ks) {
    for (int k : ks) if (s.hp[k] != piece_hp(k)) { UNSCOPED_INFO(piece_name(k) << " lost hit points"); return false; }
    return true;
}
}  // namespace

TEST_CASE("the saloon's pieces: every one found, each held at its own places", "[car_damage]") {
    const Shape s = saloon_shape();
    CHECK(s.bonnet_y == Catch::Approx(0.95f));
    CHECK(s.boot_y == Catch::Approx(1.0f));
    const Pieces pc = saloon_pieces(s);
    for (int k : { int(kDoorL), int(kDoorR), int(kBumperF), int(kBumperR), int(kBonnet), int(kBoot), int(kWingL), int(kWingR) }) {
        INFO(piece_name(k));
        CHECK(pc.has[k]);
        glm::vec3 a[4];
        CHECK(anchors(pc, k, a) >= 3);
    }
}

TEST_CASE("a frontal blow at 25 m/s crumples the nose, inward, and leaves the doors alone", "[car_damage]") {
    const Pieces pc = saloon_pieces(saloon_shape());
    State s = saloon_state();
    const uint16_t off = hit(s, pc, glm::vec3(0.0f, 0.6f, -2.2f), glm::vec3(0.0f, 0.0f, 1.0f), 25.0f, 0.0f);
    CHECK(z_most(s) < -2.2f + 4.4f / 3.0f);                 // the most in the front third
    CHECK(angle_to(s, { 0.0f, 0.0f, 1.0f }) < 30.0f);       // the cage went the way of the blow
    for (size_t i = 0; i < s.cage.pos.size(); ++i) CHECK(glm::dot(s.cage.pos[i] - s.cage.rest[i], glm::vec3(0.0f, 0.0f, 1.0f)) > -0.02f);      // (nothing pulled out the other way)
    CHECK(untouched(s, { kDoorL, kDoorR, kBumperR, kBoot, kMirrorL, kMirrorR }));
    CHECK((off & (1u << kBumperF)) != 0);                   // the bumper is gone ...
    CHECK(s.hp[kBonnet] < piece_hp(kBonnet));               // ... the bonnet's latch is hit
}

TEST_CASE("a side blow caves the door and sill in; the front and back are left", "[car_damage]") {
    const Pieces pc = saloon_pieces(saloon_shape());
    State s = saloon_state();
    hit(s, pc, glm::vec3(-0.9f, 0.7f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 14.0f, 0.0f);
    CHECK(std::abs(z_most(s)) < 1.0f);                      // the most at the door
    CHECK(angle_to(s, { 1.0f, 0.0f, 0.0f }) < 30.0f);
    float left = 0.0f, right = 0.0f;
    for (size_t i = 0; i < s.cage.pos.size(); ++i) {
        const float d = glm::distance(s.cage.pos[i], s.cage.rest[i]);
        if (s.cage.rest[i].x < 0.0f) left = std::max(left, d); else right = std::max(right, d);
    }
    CHECK(left > 2.0f * right);
    CHECK(!(s.lost & (1u << kDoorL)));                      // a blow on the door's middle dents it where it is
    CHECK(untouched(s, { kDoorR, kBumperF, kBumperR, kBonnet, kBoot, kWingR }));
}

TEST_CASE("a rear blow crumples the boot", "[car_damage]") {
    const Pieces pc = saloon_pieces(saloon_shape());
    State s = saloon_state();
    hit(s, pc, glm::vec3(0.0f, 0.65f, 2.2f), glm::vec3(0.0f, 0.0f, -1.0f), 20.0f, 0.0f);
    CHECK(z_most(s) > 2.2f - 4.4f / 3.0f);
    CHECK(angle_to(s, { 0.0f, 0.0f, -1.0f }) < 30.0f);
    CHECK(s.hp[kBumperR] < piece_hp(kBumperR));
    CHECK(s.hp[kBoot] < piece_hp(kBoot));
    CHECK(untouched(s, { kDoorL, kDoorR, kBumperF, kBonnet, kWingL, kWingR }));
}

TEST_CASE("dropped on its roof: the roof comes down and the pillars shorten", "[car_damage]") {
    const Pieces pc = saloon_pieces(saloon_shape());
    State s = saloon_state();
    hit(s, pc, glm::vec3(0.0f, 1.6f, 0.1f), glm::vec3(0.0f, -1.0f, 0.0f), 10.0f, 0.0f);
    float roof = 0.0f, sill = 0.0f;
    int shorter = 0;
    for (int st = 0; st < s.cage.stations; ++st) {
        if (std::abs(s.cage.rest[size_t(4 * st)].z - 0.1f) > 1.0f) continue;      // (the cabin's stations)
        for (int c = 0; c < 2; ++c) {
            const size_t a = size_t(4 * st + c), b = size_t(4 * st + 2 + c);
            roof = std::max(roof, s.cage.rest[b].y - s.cage.pos[b].y);
            sill = std::max(sill, s.cage.rest[a].y - s.cage.pos[a].y);
            if (glm::distance(s.cage.pos[a], s.cage.pos[b]) < glm::distance(s.cage.rest[a], s.cage.rest[b]) - 0.02f) ++shorter;
        }
    }
    CHECK(roof > 0.25f);                      // (2026-11-28: the pillars give - it shows; was 0.08)
    CHECK(roof > 2.0f * sill);
    CHECK(shorter >= 2);
    CHECK(angle_to(s, { 0.0f, -1.0f, 0.0f }) < 30.0f);
}

TEST_CASE("each piece comes off by blows at its own hinges or mounts, never by blows at the far end", "[car_damage]") {
    const Pieces pc = saloon_pieces(saloon_shape());
    for (int k = 1; k < kPieces; ++k) {
        if (!pc.has[k]) continue;
        INFO(piece_name(k));
        glm::vec3 a[4];
        REQUIRE(anchors(pc, k, a) >= 1);
        glm::vec3 in = -glm::vec3(a[0].x, 0.0f, a[0].z);
        in = glm::length(in) > 1e-3f ? glm::normalize(in) : glm::vec3(0.0f, -1.0f, 0.0f);
        State s = saloon_state();
        int blows = 0;
        while (!(s.lost & (1u << k)) && blows < 4) { hit(s, pc, a[0], in, 28.0f, 0.0f); ++blows; }
        CHECK((s.lost & (1u << k)) != 0);
        // the far end: the other end of the car, head on, as hard
        State f = saloon_state();
        const float zf = pc.c[k].z < 0.0f ? 2.2f : -2.2f;
        for (int i = 0; i < 4; ++i) hit(f, pc, glm::vec3(0.0f, 0.6f, zf), glm::vec3(0.0f, 0.0f, zf > 0.0f ? -1.0f : 1.0f), 28.0f, 0.0f);
        CHECK(!(f.lost & (1u << k)));
        CHECK(f.hp[k] == piece_hp(k));
    }
}

// ---- WINDOWS AND WHEELS (2026-11-28)
namespace {
Pieces saloon_pieces_full(const Shape& s) {
    Pieces pc = saloon_pieces(s);
    // the windows as the game cuts them: the windscreen over the bonnet's back, the rear one over the boot, the doors' and the sides'
    pc.whas[kWinFront] = true; pc.wc[kWinFront] = { 0.0f, 1.3f, -0.6f }; pc.wh[kWinFront] = { 0.7f, 0.25f, 0.15f };
    pc.whas[kWinRear] = true;  pc.wc[kWinRear] = { 0.0f, 1.3f, 1.3f };   pc.wh[kWinRear] = { 0.7f, 0.25f, 0.12f };
    pc.whas[kWinDoorL] = true; pc.wc[kWinDoorL] = { -0.88f, 1.3f, 0.0f }; pc.wh[kWinDoorL] = { 0.02f, 0.25f, 0.45f };
    pc.whas[kWinDoorR] = true; pc.wc[kWinDoorR] = { 0.88f, 1.3f, 0.0f };  pc.wh[kWinDoorR] = { 0.02f, 0.25f, 0.45f };
    for (int w = 0; w < 4; ++w) pc.wheel[w] = s.wheel[w];
    pc.wheel_r = s.wheel_r;
    return pc;
}
}  // namespace

TEST_CASE("windows: which is which, a blow beside one bursts it, the windscreen takes three shots", "[car_damage]") {
    CHECK(window_of({ 0.0f, 1.3f, -0.6f }, { 0.0f, 0.6f, -0.8f }, kFixed) == kWinFront);
    CHECK(window_of({ 0.0f, 1.3f, 1.3f }, { 0.0f, 0.6f, 0.8f }, kFixed) == kWinRear);
    CHECK(window_of({ -0.85f, 1.3f, 0.9f }, { -1.0f, 0.1f, 0.0f }, kFixed) == kWinSideL);
    CHECK(window_of({ 0.85f, 1.3f, 0.0f }, { 1.0f, 0.0f, 0.0f }, kDoorR) == kWinDoorR);
    CHECK(window_of({ 0.0f, 1.3f, 2.0f }, { 0.0f, 0.5f, 0.8f }, kBoot) == kWinRear);
    CHECK(window_of({ -1.0f, 1.1f, -0.9f }, { -1.0f, 0.0f, 0.0f }, kMirrorL) == -1);
    const Shape sh = saloon_shape();
    const Pieces pc = saloon_pieces_full(sh);
    State s = saloon_state();
    // a side blow at the left door's window at 8 m/s: that window goes, the far one stays
    hit(s, pc, { -0.9f, 1.25f, 0.0f }, { 1.0f, 0.0f, 0.0f }, 8.0f, 0.0f);
    CHECK((s.windows & (1u << kWinDoorL)) != 0);
    CHECK((s.windows & (1u << kWinDoorR)) == 0);
    CHECK((s.windows & (1u << kWinFront)) == 0);
    // a shot: a side window at once; the windscreen at the third
    State t = saloon_state();
    CHECK(window_shot(t, kWinDoorR));
    CHECK_FALSE(window_shot(t, kWinFront));
    CHECK_FALSE(window_shot(t, kWinFront));
    CHECK(window_shot(t, kWinFront));
    CHECK_FALSE(window_shot(t, kWinFront));      // (gone already)
    // a car dropped on its roof: the glass under it bursts
    State r = saloon_state();
    hit(r, pc, { 0.0f, 1.6f, 0.1f }, { 0.0f, -1.0f, 0.0f }, 9.0f, 0.0f);
    CHECK((r.windows & (1u << kWinFront)) != 0);
    CHECK((r.windows & (1u << kWinDoorL)) != 0);
    // the windows go over the wire
    std::vector<uint8_t> w = encode(s, 3);
    State u = saloon_state();
    uint8_t car = 0;
    REQUIRE(decode(w.data(), w.size(), car, u));
    CHECK(u.windows == s.windows);
}

TEST_CASE("wheels: a very hard blow at one tears it off, a hard one elsewhere does not", "[car_damage]") {
    const Shape sh = saloon_shape();
    const Pieces pc = saloon_pieces_full(sh);
    State s = saloon_state();
    // 12 m/s at the front left wheel: hurt, still on
    hit(s, pc, sh.wheel[0] + glm::vec3(-0.15f, 0.0f, 0.0f), { 1.0f, 0.0f, 0.0f }, 12.0f, 0.0f);
    CHECK((s.lost & (1u << kWheelBit)) == 0);
    CHECK(s.wheel_hp[0] < kWheelHp);
    // 22 m/s there: off - and only that one
    const uint16_t off = hit(s, pc, sh.wheel[0] + glm::vec3(-0.15f, 0.0f, 0.0f), { 1.0f, 0.0f, 0.0f }, 22.0f, 0.0f);
    CHECK((off & (1u << kWheelBit)) != 0);
    CHECK((s.lost & (1u << kWheelBit)) != 0);
    for (int w = 1; w < 4; ++w) CHECK((s.lost & (1u << (kWheelBit + w))) == 0);
    // a hard blow at the door, far from the wheels: they stay
    State d = saloon_state();
    hit(d, pc, { -0.9f, 0.8f, 0.1f }, { 1.0f, 0.0f, 0.0f }, 25.0f, 0.0f);
    for (int w = 0; w < 4; ++w) CHECK((d.lost & (1u << (kWheelBit + w))) == 0);
    // the wheel that came off goes over the wire (in `lost`)
    std::vector<uint8_t> bytes = encode(s, 1);
    State u = saloon_state();
    uint8_t car = 0;
    REQUIRE(decode(bytes.data(), bytes.size(), car, u));
    CHECK((u.lost & (1u << kWheelBit)) != 0);
    CHECK(u.wheel_hp[0] == 0.0f);
}
