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
