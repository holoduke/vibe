// What breaks beside the road (src/engine/prop_break.h): a car's blow on a post (the speed it takes to snap one,
// the momentum and energy of the blow), shots (holes, a weakened post, a lamp put out), the swing on a post, and
// the session's memory of what broke - which streaming must not lose - and its form on the network.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>

#include "engine/prop_break.h"

using namespace vibe;
using prop_break::Kind;
using prop_break::Phase;
using prop_break::Source;

TEST_CASE("a car snaps a post only above the speed that pays its energy", "[break]") {
    const float M = 1450.0f;
    // a street lamp holds a car to ~33 km/h, a sign to ~7, a plastic post to under 2
    CHECK(prop_break::hold_speed(Kind::LampPost, M) * 3.6f == Catch::Approx(32.8f).margin(1.0f));
    CHECK(prop_break::hold_speed(Kind::SignPlate, M) * 3.6f < 8.0f);
    CHECK(prop_break::hold_speed(Kind::MarkerPost, M) * 3.6f < 2.0f);
    CHECK(prop_break::hold_speed(Kind::Bale, M) == 0.0f);           // (loose on the ground: only pushed)
    CHECK_FALSE(prop_break::car_strike(Kind::LampPost, M, 25.0f / 3.6f).breaks);
    CHECK(prop_break::car_strike(Kind::LampPost, M, 25.0f / 3.6f).car_v == Catch::Approx(25.0f / 3.6f));
    CHECK(prop_break::car_strike(Kind::LampPost, M, 60.0f / 3.6f).breaks);
    // a heavier car snaps the lamp at a lower speed
    CHECK(prop_break::hold_speed(Kind::LampPost, 3000.0f) < prop_break::hold_speed(Kind::LampPost, M));
}

TEST_CASE("a lamp post at 60 km/h is a big hit, a marker post nearly nothing", "[break]") {
    const float M = 1450.0f, v = 60.0f / 3.6f;
    const prop_break::Strike lamp = prop_break::car_strike(Kind::LampPost, M, v);
    const prop_break::Strike mark = prop_break::car_strike(Kind::MarkerPost, M, v);
    const prop_break::Strike sign = prop_break::car_strike(Kind::SignPlate, M, v);
    // the lamp: down to 40 - 48 km/h, dented as by a solid blow of some 10 m/s
    CHECK(lamp.car_v * 3.6f > 40.0f);
    CHECK(lamp.car_v * 3.6f < 48.0f);
    CHECK(lamp.dent_speed > 8.0f);
    // the marker post: under half a km/h, no dent worth the name
    CHECK((v - mark.car_v) * 3.6f < 0.5f);
    CHECK(mark.dent_speed < 1.5f);
    // a sign: a km/h or two
    CHECK((v - sign.car_v) * 3.6f < 3.0f);
    CHECK(sign.car_v < v);
    // the loose part leaves faster than the car goes on (it is thrown ahead of it, not run over at once)
    CHECK(lamp.piece_v > lamp.car_v);
    CHECK(mark.piece_v > mark.car_v);
}

TEST_CASE("the blow keeps momentum and makes no energy", "[break]") {
    for (Kind k : { Kind::MarkerPost, Kind::SignPlate, Kind::SignBoard, Kind::LampPost, Kind::CornerBoard, Kind::Bale })
        for (float M : { 900.0f, 1450.0f, 2600.0f })
            for (float kmh : { 40.0f, 60.0f, 90.0f, 130.0f }) {
                const float v = kmh / 3.6f, m = prop_break::spec(k).mass;
                const prop_break::Strike s = prop_break::car_strike(k, M, v);
                if (!s.breaks) continue;
                // the car lost at least the momentum the piece got (the rest went into the ground through the post's foot)
                CHECK(M * (v - s.car_v) >= m * s.piece_v - 1e-2f * M);
                // what moves after has no more energy than the car had, and the car lost at least the post's energy
                CHECK(0.5f * M * s.car_v * s.car_v + 0.5f * m * s.piece_v * s.piece_v <= 0.5f * M * v * v + 1.0f);
                CHECK(s.absorbed >= prop_break::spec(k).energy - 1.0f);
                CHECK(s.car_v >= 0.0f);
            }
}

TEST_CASE("a pole struck at the bumper turns its top back over the car", "[break]") {
    // struck under its middle: a positive spin about up x n, larger the lower the blow
    const float low = prop_break::strike_spin(Kind::LampPost, 12.0f, 4.4f, 0.5f, 8.0f);
    const float high = prop_break::strike_spin(Kind::LampPost, 12.0f, 4.4f, 3.0f, 8.0f);
    CHECK(low > high);
    CHECK(high > 0.0f);
    CHECK(prop_break::strike_spin(Kind::LampPost, 12.0f, 4.4f, 4.4f, 8.0f) == Catch::Approx(0.0f));
    CHECK(low < 6.0f);           // (a share of a free rod's: the post is not struck in an instant)
}

TEST_CASE("shots: holes in plates, a weakened post falls, a lamp goes dark", "[break]") {
    prop_break::State reflector;
    CHECK_FALSE(prop_break::shot(reflector, Kind::ReflectorPost, true).falls);
    CHECK_FALSE(prop_break::shot(reflector, Kind::ReflectorPost, true).falls);
    CHECK(prop_break::shot(reflector, Kind::ReflectorPost, true).falls);      // (three in a plastic post)
    prop_break::State sign;
    for (int i = 0; i < 30; ++i) CHECK_FALSE(prop_break::shot(sign, Kind::SignPlate, false).falls);     // (holes in a plate never fell it)
    CHECK(prop_break::shot(sign, Kind::SignPlate, false).hole);
    for (int i = 0; i < 7; ++i) CHECK_FALSE(prop_break::shot(sign, Kind::SignPlate, true).falls);
    CHECK(prop_break::shot(sign, Kind::SignPlate, true).falls);               // (eight in its steel post)
    prop_break::State lamp;
    for (int i = 0; i < 100; ++i) CHECK_FALSE(prop_break::shot(lamp, Kind::LampPost, true).falls);     // (8 m of steel: bullets do not fell it)
    CHECK(prop_break::shot(lamp, Kind::LampPost, false, true).dark);
    CHECK(lamp.dark);
    CHECK_FALSE(prop_break::shot(lamp, Kind::LampPost, false, true).dark);    // (dark once)
}

TEST_CASE("a sign kicked by a bullet swings and comes to rest", "[break]") {
    prop_break::Swing sw;
    // a bullet 2.3 m up the post: 3.6 x 2.3 kg m2/s about the foot; 0.3 m off the post: a turn
    prop_break::swing_kick(sw, Kind::SignPlate, glm::vec2(3.6f * 2.3f, 0.0f), 3.6f * 0.3f);
    float peak = 0.0f, peak_t = 0.0f;
    for (int i = 0; i < 60; ++i) { prop_break::swing_step(sw, Kind::SignPlate, 1.0f / 60.0f); peak = std::max(peak, std::abs(sw.a.x)); peak_t = std::max(peak_t, std::abs(sw.t)); }
    CHECK(peak > 0.003f);        // a visible twitch at the plate (a few mm at 2 m) ...
    CHECK(peak < 0.05f);         // ... not a flail
    CHECK(peak_t > 0.02f);       // the plate turns on its post (a few degrees)
    CHECK(peak_t < 0.3f);
    for (int i = 0; i < 60 * 6; ++i) prop_break::swing_step(sw, Kind::SignPlate, 1.0f / 60.0f);
    CHECK(std::abs(sw.a.x) < 0.1f * peak);
    CHECK(std::abs(sw.t) < 0.1f * peak_t);
    // a long frame is as stable as many short ones
    prop_break::Swing a, b;
    prop_break::swing_kick(a, Kind::SignPlate, glm::vec2(8.0f, 0.0f), 1.0f); b = a;
    prop_break::swing_step(a, Kind::SignPlate, 0.1f);
    for (int i = 0; i < 25; ++i) prop_break::swing_step(b, Kind::SignPlate, 0.004f);
    CHECK(a.a.x == Catch::Approx(b.a.x).margin(1e-4f));
    CHECK(std::isfinite(a.t));
}

TEST_CASE("the session remembers what broke whatever is streamed", "[break]") {
    prop_break::Session S;
    const uint32_t lamp = prop_break::make_id(Source::Lamp, 4711), sign = prop_break::make_id(Source::RoadSign, 12), post = prop_break::make_id(Source::TrackPost, 3);
    CHECK(prop_break::source_of(lamp) == Source::Lamp);
    CHECK(prop_break::index_of(lamp) == 4711u);
    CHECK(lamp != prop_break::make_id(Source::Reflector, 4711));
    CHECK(S.standing_whole(lamp));
    CHECK(S.find(lamp) == nullptr);
    const uint32_t g0 = S.gen();
    CHECK(S.loosen(sign));
    CHECK_FALSE(S.loosen(sign));
    CHECK(S.phase(sign) == Phase::Loose);
    CHECK_FALSE(S.standing_whole(sign));
    CHECK(S.fall(lamp));
    CHECK_FALSE(S.fall(lamp));               // (told again - by another machine: nothing new)
    CHECK(S.dark(lamp));
    CHECK(S.gen() > g0);
    S.rest(lamp, glm::vec3(10.0f, 2.0f, -5.0f), glm::quat(0.7071f, 0.7071f, 0.0f, 0.0f));
    for (int i = 0; i < 50; ++i) S.add_hole(sign, { glm::vec3(0.01f * float(i), 2.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f) });
    // the piece is freed (out of sight) and made again (back near): what the session says is unchanged
    const prop_break::State* st = S.find(lamp);
    REQUIRE(st);
    CHECK(st->phase == Phase::Fallen);
    CHECK(st->rest_known);
    CHECK(st->rest_p.x == Catch::Approx(10.0f));
    CHECK(S.find(sign)->holes.size() == prop_break::kMaxHoles);      // (the oldest give way)
    CHECK(S.find(sign)->holes.back().p.x == Catch::Approx(0.49f));
    CHECK(S.phase(post) == Phase::Intact);
    CHECK(S.fallen() == 1);
    // a fallen one shot again: a hole, nothing else
    prop_break::State& ls = S.at(lamp);
    const prop_break::ShotOut o = prop_break::shot(ls, Kind::LampPost, true);
    CHECK_FALSE(o.falls);
    CHECK(ls.phase == Phase::Fallen);
}

TEST_CASE("a fall on the network: packed and read back, nonsense refused", "[break]") {
    prop_break::Told t; t.id = prop_break::make_id(Source::StopSign, 7); t.v = glm::vec3(12.0f, 1.0f, -3.0f); t.spin = glm::vec3(0.0f, 0.0f, 2.5f); t.why = 0;
    uint32_t to = 0; float a[3], b[3], v = -1.0f;
    prop_break::pack(t, to, a, b, v);
    prop_break::Told r;
    REQUIRE(prop_break::unpack(to, a, b, v, r));
    CHECK(r.id == t.id);
    CHECK(r.v.x == Catch::Approx(12.0f));
    CHECK(r.spin.z == Catch::Approx(2.5f));
    CHECK(r.why == 0);
    a[0] = 1e9f;
    CHECK_FALSE(prop_break::unpack(to, a, b, v, r));
    a[0] = 12.0f;
    CHECK_FALSE(prop_break::unpack(prop_break::make_id(Source(9), 1), a, b, v, r));
    CHECK_FALSE(prop_break::unpack(to, a, b, 7.0f, r));
}

// 2026-12-05 (the owner: "signs when hitting it makes the car almost stop"): what each kind costs a car at 50 and
// 100 km/h - by its mass and what snaps its post, nothing more. A sign or a plastic post a km/h or two, a big board
// several, a steel street lamp a third of the speed at 50; a loose bale is pushed (a quarter of a tonne).
TEST_CASE("the speed a car loses on each kind, at 50 and 100 km/h", "[break]") {
    const float M = 1450.0f;
    struct Band { Kind k; float lo50, hi50, lo100, hi100; };      // km/h lost
    const Band bands[] = {
        { Kind::MarkerPost,    0.0f, 0.5f,  0.0f, 0.5f },
        { Kind::ReflectorPost, 0.0f, 0.5f,  0.0f, 0.5f },
        { Kind::SignPlate,     0.5f, 2.5f,  0.5f, 2.5f },      // (50: 1.1 km/h; 100: 1.5)
        { Kind::CornerBoard,   0.3f, 2.0f,  0.3f, 2.0f },      // (plywood on two stakes: 50: 0.9; 100: 1.5)
        { Kind::SignBoard,     3.0f, 8.0f,  4.0f, 9.0f },      // (50: 5.5; 100: 7.0)
        { Kind::LampPost,     12.0f, 22.0f, 12.0f, 22.0f },    // (50: 16.5; 100: 16.4)
        { Kind::Bale,          5.0f, 10.0f, 10.0f, 20.0f },    // (pushed: 50: 7.7; 100: 15.4)
    };
    for (const Band& b : bands) {
        for (int i = 0; i < 2; ++i) {
            const float kmh = i ? 100.0f : 50.0f;
            const prop_break::Strike s = prop_break::car_strike(b.k, M, kmh / 3.6f);
            INFO(prop_break::spec(b.k).name << " at " << kmh << " km/h: the car keeps " << s.car_v * 3.6f << " km/h");
            REQUIRE(s.breaks);
            const float lost = kmh - s.car_v * 3.6f;
            CHECK(lost >= (i ? b.lo100 : b.lo50));
            CHECK(lost <= (i ? b.hi100 : b.hi50));
            CHECK(s.car_v * 3.6f > 0.6f * kmh);                          // (nothing beside the road "almost stops" a car at these speeds)
        }
    }
    // no big damage from a sign or a post: its dent is that of a touch, not a crash
    CHECK(prop_break::car_strike(Kind::SignPlate, M, 100.0f / 3.6f).dent_speed < 3.0f);
    CHECK(prop_break::car_strike(Kind::ReflectorPost, M, 100.0f / 3.6f).dent_speed < 1.5f);
}

// The box of a thing a car can snap is out of the car's way before the car can meet it, whatever the next frame does.
TEST_CASE("a post is out of the car's way before the longest next frame can bring the car to it", "[break]") {
    for (float kmh : { 10.0f, 50.0f, 100.0f, 160.0f, 250.0f }) {
        const float v = kmh / 3.6f;
        // the next frame's physics: at most kMaxTicksNext steps of 1/120 s (game_loop.cpp caps it), and the cage's
        // contact query looks (v + 5) x step x 1.5 ahead of each step
        const float worst = v * prop_break::kPhysTick * float(prop_break::kMaxTicksNext) + (v + 5.0f) * prop_break::kPhysTick * 1.5f;
        CHECK(prop_break::clear_reach(v) > worst);
        // and more than the old rule's 2.5 frames of 60 Hz (a 40 ms hitch beat that: the car met the box at full speed)
        CHECK(prop_break::clear_reach(v) > v * 2.5f / 60.0f + 0.12f);
    }
    // ...but not absurdly far: under 2.5 m at 100 km/h
    CHECK(prop_break::clear_reach(100.0f / 3.6f) < 2.5f);
}

TEST_CASE("a car that braked after its way was cleared stops against the post and pushes it over", "[break]") {
    const float M = 1450.0f, v = 1.5f;      // (below a sign's 2.0 m/s)
    REQUIRE_FALSE(prop_break::car_strike(Kind::SignPlate, M, v).breaks);
    const prop_break::Strike s = prop_break::car_push_over(Kind::SignPlate, M, v);
    CHECK(s.breaks);
    CHECK(s.car_v == 0.0f);
    CHECK(s.piece_v <= 0.6f);
    CHECK(s.absorbed == Catch::Approx(0.5f * M * v * v));
    CHECK(s.dent_speed < 1.5f);
}

TEST_CASE("the session: what a car is about to snap is out of the cars' boxes until it falls or is left", "[break]") {
    prop_break::Session S;
    const uint32_t sign = prop_break::make_id(Source::RoadSign, 3), lamp = prop_break::make_id(Source::Lamp, 9);
    CHECK(S.solid_for_cars(sign));
    S.set_car_clear(sign, true);
    S.set_car_clear(sign, true);
    CHECK(S.car_cleared().size() == 1);
    CHECK_FALSE(S.solid_for_cars(sign));
    CHECK(S.solid_for_cars(lamp));
    CHECK(S.standing_whole(sign));           // (still drawn whole: only its box is out of the way)
    S.set_car_clear(sign, false);
    CHECK(S.solid_for_cars(sign));
    S.fall(lamp);
    CHECK_FALSE(S.solid_for_cars(lamp));
}
