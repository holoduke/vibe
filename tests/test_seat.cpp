// The player on a seat (game/seat_choice.h, npc::World::set_player_seats, net_state.h protocol 53, state/player_seat.h):
// which seat the prompt offers, the NPCs keeping off a seat a player holds, where he stands after getting up, the wire.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <vector>

#include "engine/net/net_state.h"
#include "engine/vk_engine/state/player_seat.h"
#include "game/seat_choice.h"
#include "npc/npc.h"

using namespace vibe;
namespace sc = vibe::game::seat;

namespace {
sc::Spot spot(glm::vec3 p, float yaw, int kind, bool free = true) { sc::Spot s; s.p = p; s.yaw = yaw; s.kind = kind; s.free = free; return s; }
bool near3(glm::vec3 a, glm::vec3 b, float e = 1e-3f) { return glm::distance(a, b) < e; }

npc::Road ring_road() {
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
// A small place: a counter with two stools, a table with chairs, two sunbeds - and a desk (no seat for a player).
const char* kPlace =
    "node a -6 0 0\nnode b -6 0 10\nnode bar -12 0 10\nlink a b\nlink b bar\n"
    "seat stool -15 0.8 11 1.57\nseat stool -15 0.8 12.2 1.57\nseat chair -13 0.5 14 0\nseat chair -12 0.5 14 0\n"
    "seat bench -7 0.5 -8 0\nseat desk -9 0.5 4 0\nseat sunbed -3 0.43 16 1.57\nseat sunbed -3 0.43 18 1.57\n"
    "spot browse -12 0 8 0\nspot pay -14 0 6 1.57\n";
}  // namespace

TEST_CASE("seat: the site files' kinds a player may use", "[seat]") {
    CHECK(sc::kind_of("chair") == sc::Chair);
    CHECK(sc::kind_of("bench") == sc::Chair);
    CHECK(sc::kind_of("booth") == sc::Chair);
    CHECK(sc::kind_of("stool") == sc::Stool);
    CHECK(sc::kind_of("sunbed") == sc::Sunbed);
    CHECK(sc::kind_of("towel") == sc::Towel);
    CHECK(sc::kind_of("desk") == -1);          // (somebody's work)
    CHECK(sc::kind_of("guardseat") == -1);
    CHECK(sc::kind_of("spotseat") == -1);
    CHECK(sc::lying(sc::Sunbed));
    CHECK_FALSE(sc::lying(sc::Stool));
}

TEST_CASE("seat: the prompt offers the free seat within reach that he faces", "[seat]") {
    const glm::vec3 feet(0.0f, 0.0f, 0.0f), north(0.0f, 0.0f, -1.0f);
    std::vector<sc::Spot> s = {
        spot({ 0.0f, 0.46f, -1.2f }, 0.0f, sc::Chair),          // 0: ahead, 1.2 m
        spot({ 0.0f, 0.46f, -0.9f }, 0.0f, sc::Chair, false),   // 1: nearer, but taken
        spot({ 0.0f, 0.46f, 1.0f }, 0.0f, sc::Chair),           // 2: behind him
        spot({ 3.0f, 0.46f, 0.0f }, 0.0f, sc::Chair),           // 3: out of reach
        spot({ 0.4f, 3.46f, -1.0f }, 0.0f, sc::Chair),          // 4: a floor up
        spot({ 0.0f, 0.78f, -1.4f }, 0.0f, -1),                 // 5: no seat for a player
    };
    CHECK(sc::choose(s, feet, north) == 0);
    s[0].free = false;
    CHECK(sc::choose(s, feet, north) == -1);                    // (nothing else ahead and free)
    CHECK(sc::choose(s, feet, -north) == 2);                    // (turned round)
    // right by one (within 0.6 m): any way he looks
    s.push_back(spot({ 0.5f, 0.46f, 0.2f }, 0.0f, sc::Stool));
    CHECK(sc::choose(s, feet, north) == 6);                     // (the one ahead taken, the near one beside him)
    // a sunbed is reached further: its seat point is near the middle of a 2 m bed
    std::vector<sc::Spot> b = { spot({ 0.0f, 0.43f, -1.8f }, 0.0f, sc::Sunbed), spot({ 0.0f, 0.46f, -1.8f }, 0.0f, sc::Chair) };
    CHECK(sc::choose(b, feet, north) == 0);
    b[0].free = false;
    CHECK(sc::choose(b, feet, north) == -1);
    // of two ahead the nearer one
    std::vector<sc::Spot> two = { spot({ 0.3f, 0.46f, -1.4f }, 0.0f, sc::Chair), spot({ -0.2f, 0.46f, -0.9f }, 0.0f, sc::Chair) };
    CHECK(sc::choose(two, feet, north) == 1);
}

TEST_CASE("seat: the root goes from where he stood to the seat, and from the seat to where he stands", "[seat]") {
    const sc::Spot chair = spot({ 2.0f, 0.46f, 0.0f }, 1.5708f, sc::Chair);      // (facing +x)
    const glm::vec3 to = sc::seated_root(chair, 0.0f);
    CHECK(near3(to, glm::vec3(2.30f, 0.0f, 0.0f)));             // (0.30 m in front of the seat point, on the floor)
    const sc::Spot bed = spot({ 2.0f, 0.43f, 0.0f }, 1.5708f, sc::Sunbed);
    CHECK(near3(sc::seated_root(bed, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f)));
    CHECK(sc::seated_root(chair, -5.0f).y == 0.46f - 1.0f);      // (a floor far below the seat is not his)
    sc::Path p; p.from = glm::vec3(0.0f); p.from_yaw = 3.0f; p.to = to; p.to_yaw = -3.0f;
    CHECK(near3(sc::approach_root(p, 0.0f), p.from));
    CHECK(near3(sc::approach_root(p, 0.6f), p.to));             // (there by 60 %: the rest is the clip's sitting down)
    CHECK(near3(sc::approach_root(p, 1.0f), p.to));
    // the turn goes the short way round (3 -> -3 rad is 0.28 rad, through pi)
    for (float t = 0.0f; t <= 1.0f; t += 0.05f) {
        const float y = sc::approach_yaw(p, t);
        CHECK((y >= 2.99f && y <= 3.2833f + 1e-3f));
    }
    CHECK(std::abs(std::remainder(sc::approach_yaw(p, 1.0f) - (-3.0f), 6.2831853f)) < 1e-4f);
    const glm::vec3 stand(2.0f, 0.0f, 0.8f);
    CHECK(near3(sc::leave_root(to, stand, 0.0f), to));
    CHECK(near3(sc::leave_root(to, stand, 0.35f), to));          // (standing up: the root stays)
    CHECK(near3(sc::leave_root(to, stand, 1.0f), stand));
    CHECK(sc::down(0.0f, false, 0.0f) == 0.0f);
    CHECK(sc::down(1.0f, false, 0.0f) == 1.0f);
    CHECK(sc::down(1.0f, true, 1.0f) == 0.0f);
}

TEST_CASE("seat: he gets up to a free place beside the seat - behind a stool, beside a sunbed, never into what is taken", "[seat]") {
    const float yaw = 0.7f;
    const glm::vec3 f = sc::fwd_of(yaw), r = sc::right_of(yaw);
    const glm::vec3 came(9.0f, 0.0f, 9.0f);
    auto all_free = [](glm::vec3) { return true; };
    // a stool: the counter is in front of it - he stands behind
    const sc::Spot stool = spot({ 1.0f, 0.78f, 2.0f }, yaw, sc::Stool);
    bool found = false;
    glm::vec3 p = sc::stand_spot(stool, 0.0f, came, all_free, &found);
    CHECK(found);
    CHECK(glm::dot(p - glm::vec3(stool.p.x, 0.0f, stool.p.z), f) < -0.5f);
    CHECK(p.y == 0.0f);
    // a sunbed: beside it
    const sc::Spot bed = spot({ 1.0f, 0.43f, 2.0f }, yaw, sc::Sunbed);
    p = sc::stand_spot(bed, 0.0f, came, all_free, &found);
    CHECK(std::abs(glm::dot(p - glm::vec3(bed.p.x, 0.0f, bed.p.z), r)) > 0.7f);
    CHECK(std::abs(glm::dot(p - glm::vec3(bed.p.x, 0.0f, bed.p.z), f)) < 0.1f);
    // a chair: in front of it
    const sc::Spot chair = spot({ 1.0f, 0.46f, 2.0f }, yaw, sc::Chair);
    p = sc::stand_spot(chair, 0.0f, came, all_free, &found);
    CHECK(glm::dot(p - glm::vec3(chair.p.x, 0.0f, chair.p.z), f) > 0.5f);
    // the first place taken (furniture, somebody): the next
    const glm::vec3 first = sc::stand_candidates(bed, 0.0f).front();
    p = sc::stand_spot(bed, 0.0f, came, [&](glm::vec3 q) { return glm::distance(q, first) > 0.05f; }, &found);
    CHECK(found);
    CHECK(glm::distance(p, first) > 0.5f);
    for (const glm::vec3& q : sc::stand_candidates(bed, 0.0f)) CHECK(glm::length(glm::vec2(q.x - bed.p.x, q.z - bed.p.z)) > 0.7f);      // (none on the bed)
    // nothing free beside it: where he came from
    p = sc::stand_spot(bed, 0.0f, came, [&](glm::vec3 q) { return glm::distance(q, came) < 0.01f; }, &found);
    CHECK(found);
    CHECK(near3(p, came));
    p = sc::stand_spot(bed, 0.0f, came, [](glm::vec3) { return false; }, &found);
    CHECK_FALSE(found);
    CHECK(near3(p, came));
}

TEST_CASE("seat: the seated eye - low over a chair, up the raised back of a sunbed", "[seat]") {
    const sc::Spot chair = spot({ 0.0f, 0.46f, 0.0f }, 0.0f, sc::Chair);
    const glm::vec3 e = sc::seated_eye(chair);
    CHECK(e.y > 1.1f);
    CHECK(e.y < 1.3f);
    const sc::Spot bed = spot({ 0.0f, 0.435f, 0.0f }, 0.0f, sc::Sunbed);      // (faces -z: the feet that way)
    const glm::vec3 b = sc::seated_eye(bed);
    CHECK(b.y > 0.8f);
    CHECK(b.y < 1.1f);
    CHECK(b.z > 0.3f);                                          // (the head toward the back rest, away from the feet)
    CHECK(sc::settle_pitch(sc::Sunbed, 0.0f) > 0.0f);            // (lying: looks up and forward)
    CHECK(sc::settle_pitch(sc::Chair, -0.2f) == -0.2f);
}

TEST_CASE("seat: a seat a player holds - who sits on it gets up, who walks to it re-picks, nobody takes it until let go", "[seat][npc]") {
    npc::World w;
    REQUIRE(w.load_site_text(kPlace, glm::vec3(0.0f)));
    w.set_road(ring_road());
    w.populate(11);
    std::vector<npc::World::SeatInfo> seats;
    w.seat_list(seats);
    REQUIRE(seats.size() == 8);
    int stool = -1;
    for (size_t i = 0; i < seats.size(); ++i) if (seats[i].kind == "stool") { stool = int(i); break; }
    REQUIRE(stool >= 0);
    CHECK(sc::kind_of(seats[size_t(stool)].kind) == sc::Stool);
    const glm::vec3 at = seats[size_t(stool)].p;
    auto on_it = [&]() { for (const npc::View& v : w.state()) if (v.kind == npc::Kind::Person && !v.hidden && v.pose == npc::Pose::Sit && glm::distance(v.pos, at) < 0.4f) return true; return false; };
    auto user_of = [&]() { w.seat_list(seats); return seats[size_t(stool)]; };
    float t = 0.0f;
    for (; t < 3600.0f && !on_it(); t += 0.05f) w.update(0.05f);
    REQUIRE(on_it());
    CHECK(user_of().taken);
    // the player holds it (on his way to it, or on it): every frame
    const std::vector<int> held = { stool };
    w.set_player_seats(held);
    float off_after = -1.0f;
    for (float s = 0.0f; s < 600.0f; s += 0.05f) {
        w.update(0.05f);
        w.set_player_seats(held);
        if (off_after < 0.0f && !on_it()) off_after = s;
        if (off_after >= 0.0f) REQUIRE_FALSE(on_it());           // (nobody sits there again; he is getting up, then gone)
        if (off_after >= 0.0f && s > off_after + 10.0f) { REQUIRE(user_of().player); REQUIRE_FALSE(user_of().taken); }
        REQUIRE(w.sane());
    }
    std::printf("held seat: the guest was off it %.1f s after the player took it\n", double(off_after));
    CHECK(off_after >= 0.0f);
    CHECK(off_after < 12.0f);
    // every seat held at once (several players): the world stays whole
    std::vector<int> every;
    for (size_t i = 0; i < seats.size(); ++i) every.push_back(int(i));
    for (float s = 0.0f; s < 120.0f; s += 0.05f) { w.set_player_seats(every); w.update(0.05f); REQUIRE(w.sane()); }
    w.seat_list(seats);
    for (const auto& s : seats) CHECK(s.player);
    // let go: a seat like any other again
    w.set_player_seats({});
    w.seat_list(seats);
    for (const auto& s : seats) CHECK_FALSE(s.player);
    for (t = 0.0f; t < 3600.0f && !on_it(); t += 0.05f) w.update(0.05f);
    CHECK(on_it());
    // a stool kept for a talk (keep_stools) is free for the player - and his once he holds it
    w.keep_stools(at + glm::vec3(0.6f, -0.8f, 0.0f), 1.35f);
    w.seat_list(seats);
    CHECK_FALSE((seats[size_t(stool)].taken && !on_it()));
    w.set_player_seats(held);
    w.keep_stools(at + glm::vec3(0.6f, -0.8f, 0.0f), 0.0f);      // (the talk's keeping ends: the player's hold stays)
    for (float s = 0.0f; s < 30.0f; s += 0.05f) { w.set_player_seats(held); w.update(0.05f); }
    CHECK(user_of().player);
}

TEST_CASE("seat: on the wire (protocol 53) - the seat, the kind, how far he sat down", "[seat][net]") {
    net::PlayerState s;
    s.px = 100.0f; s.py = 1.2f; s.pz = -40.0f;
    s.seat = uint8_t(kSeatOn | 2u);
    s.seat_t = 0.62f; s.seat_x = 100.3f; s.seat_y = 0.43f; s.seat_z = -41.1f; s.seat_yaw = -1.2f;
    const net::PlayerState u = net::unpack_state(net::pack_state(s));
    const PlayerSeat p = seat_from_net(u);
    CHECK(p.active);
    CHECK(p.kind == 2);
    CHECK_FALSE(p.leaving);
    CHECK(std::abs(p.phase - 0.62f) < 0.005f);
    CHECK(glm::distance(p.seat_pos, glm::vec3(100.3f, 0.43f, -41.1f)) < 0.02f);
    CHECK(std::abs(std::remainder(p.seat_yaw - (-1.2f), 6.2831853f)) < 0.013f);
    // getting up
    s.seat = uint8_t(kSeatOn | kSeatLeaving | 1u); s.seat_t = 0.3f;
    const PlayerSeat q = seat_from_net(net::unpack_state(net::pack_state(s)));
    CHECK(q.leaving);
    CHECK(q.kind == 1);
    CHECK(q.phase == 1.0f);
    CHECK(std::abs(q.leave_phase - 0.3f) < 0.005f);
    // not seated
    net::PlayerState n;
    CHECK_FALSE(seat_from_net(net::unpack_state(net::pack_state(n))).active);
    // between two states on the same seat: how far he sat down between them
    net::PlayerState a = s, b = s;
    a.seat = b.seat = uint8_t(kSeatOn); a.seat_t = 0.2f; b.seat_t = 0.6f;
    CHECK(std::abs(net::mix_state(a, b, 0.5f).seat_t - 0.4f) < 1e-4f);
}

TEST_CASE("net: a player's chosen outfit on the wire (protocol 54) beside his body's choice", "[seat][net]") {
    CHECK(net::kProtocolVersion >= 54);
    net::PlayerState s;
    s.px = 3.0f; s.body = 1; s.outfit = 1;
    net::PlayerState u = net::unpack_state(net::pack_state(s));
    CHECK(u.body == 1);
    CHECK(u.outfit == 1);
    s.body = 2; s.outfit = 7;
    u = net::unpack_state(net::pack_state(s));
    CHECK(u.body == 2);
    CHECK(u.outfit == 7);
    s.body = 0; s.outfit = 200;                                 // (more than the wire holds: the last it can say)
    u = net::unpack_state(net::pack_state(s));
    CHECK(u.body == 0);
    CHECK(u.outfit == 7);
    net::PackedState p = net::pack_state(s);
    p.body = 0x0Fu;                                             // (a body that is no choice: the soldier)
    CHECK(net::unpack_state(p).body == 0);
}
