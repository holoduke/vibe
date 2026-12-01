// What is between a source and the ear (engine/sound_occlusion.h): the classification maths.
#include "engine/sound_occlusion.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <vector>

namespace so = vibe::sound_occl;
using Catch::Approx;

namespace {
float db(float energy) { return -10.0f * std::log10(energy); }
}

TEST_CASE("diffraction: nothing when the line clears, about 5 dB grazing, more the deeper the shadow, highs lose more", "[sound][occl]") {
    // clear by a lot: nothing
    REQUIRE(so::barrier_db(-5.0f, 0.0f, so::kHiHz, 99.0f, 99.0f) == 0.0f);
    // grazing: 10 log10(3)
    REQUIRE(so::barrier_db(0.0f, 0.0f, so::kLoHz, 99.0f, 99.0f) == Approx(4.77f).margin(0.01f));
    // no step from clear to grazing to deep
    float prev = 0.0f;
    for (float z = -2.0f; z < 20.0f; z += 0.001f) {       // (a millimetre: at 2 kHz the first centimetre past grazing is steep)
        const float a = so::barrier_db(z, 0.0f, so::kHiHz, so::kCapHiSingle, so::kCapHiDouble);
        REQUIRE(a >= prev - 1.0e-4f);
        REQUIRE(a - prev < 1.0f);
        prev = a;
    }
    // a wall 1 m over the line: the highs lose much more than the lows
    const so::Band b = so::barrier(0.2f, 0.0f);
    REQUIRE(db(b.hi) > db(b.lo) + 6.0f);
    // capped
    REQUIRE(db(so::barrier(500.0f, 0.0f).lo) == Approx(so::kCapLoSingle).margin(0.01f));
    // a rounded slope (many small kinks, a short way over) is hardly more than one edge; a row of hills is
    REQUIRE(db(so::barrier(1.0f, 20.0f, 10).hi) - db(so::barrier(1.0f, 20.0f, 2).hi) < 2.0f);
    REQUIRE(db(so::barrier(30.0f, 200.0f, 6).hi) - db(so::barrier(30.0f, 200.0f, 2).hi) > 8.0f);
    // thick (two edges): more than thin for the same z
    REQUIRE(db(so::barrier(1.0f, 10.0f).hi) > db(so::barrier(1.0f, 0.0f).hi));
}

TEST_CASE("the way over the land: a ridge is one edge, a flat-topped hill two, a clear line none", "[sound][occl]") {
    const so::Pt ear{ 0.0f, 2.0f }, src{ 200.0f, 1.0f };
    // flat ground: clear (z < 0)
    std::vector<so::Pt> flat; for (int i = 1; i < 40; ++i) flat.push_back({ float(i) * 5.0f, 0.0f });
    so::Over o = so::over_the_top(ear, src, flat.data(), flat.size());
    REQUIRE(o.edges == 0);
    REQUIRE(o.z < 0.0f);
    // one sharp ridge 20 m high in the middle
    std::vector<so::Pt> ridge = flat; ridge[19].h = 20.0f;
    o = so::over_the_top(ear, src, ridge.data(), ridge.size());
    REQUIRE(o.edges == 1);
    const float expect = std::hypot(100.0f, 18.0f) + std::hypot(100.0f, 19.0f) - std::hypot(200.0f, 1.0f);
    REQUIRE(o.z == Approx(expect).margin(0.01f));
    REQUIRE(o.e == 0.0f);
    // a mountain with a flat top 60 m wide: two edges, e the width
    std::vector<so::Pt> hill = flat; for (auto& p : hill) if (p.s >= 70.0f && p.s <= 130.0f) p.h = 40.0f;
    o = so::over_the_top(ear, src, hill.data(), hill.size());
    REQUIRE(o.edges == 2);
    REQUIRE(o.e == Approx(60.0f).margin(0.01f));
    // and it is heard as a hill: the rumble comes over, the highs hardly
    const so::Band b = so::barrier(o.z, o.e, o.edges);
    REQUIRE(db(b.lo) >= 20.0f);
    REQUIRE(db(b.hi) >= 30.0f);
}

TEST_CASE("the way round a box: both sides, the shorter one nearer", "[sound][occl]") {
    // a 10 x 4 box across the line from (0,-20) to (0,20), off-centre (more of it to +x)
    const so::Round r = so::round_the_sides(0.0f, -20.0f, 0.0f, 20.0f, -3.0f, -2.0f, 7.0f, 2.0f);
    REQUIRE(r.z[0] < 1.0e8f);
    REQUIRE(r.z[1] < 1.0e8f);
    const float near = (std::min)(r.z[0], r.z[1]), far = (std::max)(r.z[0], r.z[1]);
    // the -x side: past (-3,-2) and (-3,2)
    const float expect = 2.0f * std::hypot(3.0f, 18.0f) + 4.0f - 40.0f;
    REQUIRE(near == Approx(expect).margin(0.01f));
    REQUIRE(far > near);
    REQUIRE(so::segment_cuts_rect(0.0f, -20.0f, 0.0f, 20.0f, -3.0f, -2.0f, 7.0f, 2.0f));
    REQUIRE_FALSE(so::segment_cuts_rect(-5.0f, -20.0f, -5.0f, 20.0f, -3.0f, -2.0f, 7.0f, 2.0f));
}

TEST_CASE("trees: one is barely there, a row of them is, woods take the highs a metre at a time", "[sound][occl]") {
    REQUIRE(db(so::foliage(0.0f, 1).hi) < 1.5f);
    REQUIRE(db(so::foliage(0.0f, 8).hi) > 8.0f);
    REQUIRE(db(so::foliage(0.0f, 8).lo) < 2.0f);
    REQUIRE(db(so::foliage(5.0f, 0).hi) == Approx(0.0f));                     // a few metres of woods: nothing
    REQUIRE(db(so::foliage(100.0f, 0).hi) == Approx(8.0f).margin(0.01f));     // 0.08 dB a metre
    REQUIRE(db(so::foliage(1000.0f, 0).hi) == Approx(16.0f).margin(0.01f));   // no more beyond 200 m
}

TEST_CASE("materials and enclosures: a car's open windows let the outside in", "[sound][occl]") {
    REQUIRE(so::material_of(0.1f, false) == so::Mat::Thin);
    REQUIRE(so::material_of(0.5f, false) == so::Mat::Wall);
    REQUIRE(so::material_of(8.0f, false) == so::Mat::Building);
    REQUIRE(so::material_of(80.0f, false) == so::Mat::Rock);
    REQUIRE(so::material_of(2.0f, true) == so::Mat::CarBody);
    REQUIRE(db(so::cabin(0.0f).hi) == Approx(so::kCabinClosed.hi_db).margin(0.01f));
    REQUIRE(db(so::cabin(1.0f).hi) == Approx(so::kCabinOpen.hi_db).margin(0.01f));
    // one window down (a sixth): far more of the highs than shut
    REQUIRE(db(so::cabin(1.0f / 6.0f).hi) < so::kCabinClosed.hi_db - 10.0f);
}

TEST_CASE("own vehicle sources are never enclosure-muffled; the world outside is, by the cabin's openings", "[sound][occl]") {
    // whatever enclosure the listener is in, a source on the listener's own vehicle loses nothing to it
    for (float open : { 0.0f, 0.15f, 0.5f, 0.85f, 1.0f })
        for (int room = 0; room < 2; ++room)
            for (int cab = 0; cab < 2; ++cab)
                for (int src_room = 0; src_room < 2; ++src_room) {
                    so::Enclosures e;
                    e.cabin = cab != 0; e.cabin_open = open; e.room = room != 0; e.source_room = src_room != 0; e.own_vehicle = true;
                    uint16_t what = 0xffff;
                    const so::Band b = so::enclosures(e, &what);
                    REQUIRE(b.lo == 1.0f);
                    REQUIRE(b.hi == 1.0f);
                    REQUIRE(what == 0);
                    const so::Result r = so::to_result(b);
                    REQUIRE(r.gain == 1.0f);
                    REQUIRE(r.cutoff_hz == 20000.0f);
                }
    // the same place, not the own vehicle: a closed cabin takes kCabinClosed, an open one less, never more
    so::Enclosures shut; shut.cabin = true; shut.cabin_open = 0.0f;
    uint16_t what = 0;
    const so::Band bs = so::enclosures(shut, &what);
    REQUIRE(db(bs.lo) == Approx(so::kCabinClosed.lo_db).margin(0.01f));
    REQUIRE(db(bs.hi) == Approx(so::kCabinClosed.hi_db).margin(0.01f));
    REQUIRE((what & so::kInCabin) != 0);
    float prev = 0.0f;
    for (float open = 0.0f; open <= 1.0f; open += 0.05f) {
        so::Enclosures e; e.cabin = true; e.cabin_open = open;
        const so::Result r = so::to_result(so::enclosures(e));
        REQUIRE(r.gain >= prev - 0.01f);
        prev = r.gain;
        // a sound of the outside at the ear (wind, rain) has the same rule
        REQUIRE(so::outside_at_ear_in_cabin(open).gain == Approx(r.gain).margin(1.0e-6f));
    }
}

TEST_CASE("two bands become a gain and a low-pass that give each band its loss", "[sound][occl]") {
    // nothing between
    so::Result r = so::to_result({});
    REQUIRE(r.gain == Approx(1.0f));
    REQUIRE(r.cutoff_hz == 20000.0f);
    REQUIRE(r.blocked == Approx(0.0f));
    // equal loss: gain only
    r = so::to_result(so::band({ 6.0f, 6.0f }));
    REQUIRE(r.gain == Approx(0.501f).margin(0.002f));
    REQUIRE(r.cutoff_hz == 20000.0f);
    // a wall: the round trip gives back the two bands' losses
    for (so::Loss l : { so::Loss{ 6.0f, 20.0f }, so::Loss{ 10.0f, 26.0f }, so::Loss{ 3.0f, 9.0f }, so::Loss{ 20.0f, 40.0f } }) {
        r = so::to_result(so::band(l));
        const float lo = r.gain * so::pair_response(so::kLoHz, r.cutoff_hz), hi = r.gain * so::pair_response(so::kHiHz, r.cutoff_hz);
        REQUIRE(-20.0f * std::log10(lo) == Approx(l.lo_db).margin(0.1f));
        if (r.cutoff_hz > so::kMinCorner * 1.01f) REQUIRE(-20.0f * std::log10(hi) == Approx(l.hi_db).margin(0.1f));
        else REQUIRE(-20.0f * std::log10(hi) <= l.hi_db + 0.1f);       // (at the lowest corner the highs keep a little more)
        REQUIRE(r.gain <= 1.0f);
    }
    // more loss of the highs: a lower corner, never a higher one
    float prev = 30000.0f;
    for (float hi = 0.0f; hi < 40.0f; hi += 0.5f) {
        r = so::to_result(so::band({ 0.0f, hi }));
        REQUIRE(r.cutoff_hz <= prev + 0.01f);
        prev = r.cutoff_hz;
    }
}
