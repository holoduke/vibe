// The service station's record player (engine/station_music.h): records in turn with a gap, a skipped
// record fades and the next begins, one record loops; the WAV reader takes what the generator writes.
#include "engine/station_music.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <cstdio>
#include <vector>

namespace sm = vibe::station_music;
using Catch::Approx;

namespace {
std::vector<sm::Record> records(int n, size_t len) {
    std::vector<sm::Record> r(static_cast<size_t>(n));
    for (int k = 0; k < n; ++k) {
        r[size_t(k)].rate = 1000; r[size_t(k)].title = "t";
        r[size_t(k)].pcm.assign(len, int16_t(3276 * (k + 1)));       // record k is a constant 0.1 x (k + 1)
    }
    return r;
}
}  // namespace

TEST_CASE("records play in turn with a gap of nothing between them, and come round again", "[station-music]") {
    const auto recs = records(3, 100);
    sm::RecordPlayer p;
    p.set(&recs, 20, 10);
    std::vector<float> out(3 * 120 + 50);
    // (asked for in uneven blocks, as a device does)
    size_t at = 0;
    for (size_t n : { size_t(7), size_t(64), size_t(1), size_t(200), size_t(138) }) { REQUIRE(p.read(out.data() + at, n) == n); at += n; }
    REQUIRE(at == out.size());
    for (int k = 0; k < 3; ++k) {
        const size_t b = size_t(k) * 121;      // (one sample of nothing where a record is found at its end)
        REQUIRE(out[b] == Approx(0.1f * float(k + 1)).margin(0.001));
        REQUIRE(out[b + 99] == Approx(0.1f * float(k + 1)).margin(0.001));
        for (size_t i = 100; i < 121; ++i) REQUIRE(out[b + i] == 0.0f);
    }
    REQUIRE(out[363] == Approx(0.1f).margin(0.001));      // the first again
    REQUIRE(p.now() == 0);
}

TEST_CASE("a skipped record fades out without a step and the next begins from its start", "[station-music]") {
    const auto recs = records(2, 5000);
    sm::RecordPlayer p;
    p.set(&recs, 30, 50);
    std::vector<float> a(100), b(200);
    p.read(a.data(), a.size());
    REQUIRE(p.now() == 0);
    p.skip();
    p.read(b.data(), b.size());
    float prev = a.back();
    for (size_t i = 0; i < 50; ++i) { REQUIRE(prev - b[i] <= 0.1f / 50.0f + 1e-4f); REQUIRE(b[i] <= prev + 1e-6f); prev = b[i]; }
    REQUIRE(b[49] == Approx(0.0f).margin(0.003));
    for (size_t i = 50; i < 60; ++i) REQUIRE(b[i] == 0.0f);          // a third of the gap
    REQUIRE(b[60] == Approx(0.2f).margin(0.001));
    REQUIRE(p.now() == 1);
    // two presses while it fades are one change
    p.skip(); p.read(a.data(), 10); p.skip(); p.read(a.data(), 90);
    REQUIRE(p.now() == 0);
}

TEST_CASE("a player with one record loops it without a gap; with none it is silent", "[station-music]") {
    const auto recs = records(1, 40);
    sm::RecordPlayer p;
    p.set(&recs, 500, 10);
    std::vector<float> out(200, 9.0f);
    p.read(out.data(), out.size());
    int zeros = 0;
    for (float v : out) { if (v == 0.0f) ++zeros; else REQUIRE(v == Approx(0.1f).margin(0.001)); }
    REQUIRE(zeros == 4);                                             // (one sample at each turn)
    sm::RecordPlayer q;
    const std::vector<sm::Record> none;
    q.set(&none, 10, 10);
    q.read(out.data(), out.size());
    for (float v : out) REQUIRE(v == 0.0f);
}

TEST_CASE("the WAV reader takes mono 16 bit and refuses anything else", "[station-music]") {
    const std::string path_s = vibe::test::tmp_path("station_music.wav").string(); const char* path = path_s.c_str();      // (this process's own: test_tmp.h)
    auto write = [&](int channels, int bits) {
        FILE* f = std::fopen(path, "wb");
        REQUIRE(f != nullptr);
        const uint32_t n = 6, rate = 24000;
        auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
        auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
        std::fwrite("RIFF", 1, 4, f); u32(36 + n); std::fwrite("WAVE", 1, 4, f);
        std::fwrite("fmt ", 1, 4, f); u32(16); u16(1); u16(uint16_t(channels)); u32(rate); u32(rate * 2); u16(2); u16(uint16_t(bits));
        std::fwrite("data", 1, 4, f); u32(n);
        for (int16_t v : { int16_t(100), int16_t(-200), int16_t(32767) }) std::fwrite(&v, 2, 1, f);
        std::fclose(f);
    };
    write(1, 16);
    sm::Record r;
    REQUIRE(sm::read_wav(path, r));
    REQUIRE(r.rate == 24000);
    REQUIRE(r.pcm.size() == 3);
    REQUIRE(r.pcm[1] == -200);
    write(2, 16);
    sm::Record s;
    REQUIRE_FALSE(sm::read_wav(path, s));
    std::remove(path);
    REQUIRE_FALSE(sm::read_wav("no_such_file.wav", s));
}

// LAN: "record r began at the moment T" is all that is told; every machine finds the same place from it.
TEST_CASE("a player set to a moment of the shared clock plays what one that ran from the start plays", "[station-music][net]") {
    const auto recs = records(3, 100);
    const std::vector<size_t> len{ 100, 100, 100 };
    sm::RecordPlayer a, b;
    a.set(&recs, 20, 10);
    b.set(&recs, 20, 10);
    std::vector<float> oa(64), ob(64);
    for (uint64_t t : { uint64_t(0), uint64_t(37), uint64_t(99), uint64_t(105), uint64_t(121), uint64_t(250), uint64_t(362), uint64_t(363 + 40), uint64_t(5 * 363 + 130) }) {
        sm::RecordPlayer run;
        run.set(&recs, 20, 10);
        std::vector<float> skip(size_t(t) + 1);
        if (t > 0) run.read(skip.data(), size_t(t));
        run.read(oa.data(), oa.size());
        b.seek(sm::spot_at(len, 20, 0, t));
        b.read(ob.data(), ob.size());
        for (size_t i = 0; i < oa.size(); ++i) { INFO("t " << t << " sample " << i); REQUIRE(ob[i] == oa[i]); }
        REQUIRE(b.now() == run.now());
    }
    // (begun at another record: the same, one record on)
    const sm::Spot s = sm::spot_at(len, 20, 2, 130);
    REQUIRE(s.rec == 0);
    REQUIRE(s.pos == 9);
    REQUIRE(sm::spot_at({}, 20, 0, 50).rec == 0);
}
