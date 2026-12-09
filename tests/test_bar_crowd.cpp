// The bar's crowd (engine/bar_crowd.h): who dances what on the beat, and what a group standing together does.
#include "engine/bar_crowd.h"

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <set>
#include <string>
#include <vector>

using namespace barcrowd;

TEST_CASE("the bar's dances: at least a dozen, each played near the pace it was made at", "[barcrowd]") {
    std::set<std::string> names;
    for (const DanceClip& c : kDances) { names.insert(c.name); CHECK(c.beats > 0); CHECK(c.bpm > 60.0f); }
    CHECK(names.size() >= 12);
    CHECK(int(names.size()) == kDanceCount);
    // (a clip made at 120 to a track at 60 is danced double time; to one at 240 half time)
    CHECK(tempo_fit(DanceClip{ "x", 120.0f, 8, 0 }, 60.0f).mult == 2.0f);
    CHECK(tempo_fit(DanceClip{ "x", 120.0f, 8, 0 }, 240.0f).mult == 0.5f);
    CHECK(tempo_fit(DanceClip{ "x", 120.0f, 8, 0 }, 117.0f).mult == 1.0f);
    for (float bpm = 50.0f; bpm < 200.0f; bpm += 0.7f) {      // (never off by more than the slack)
        const TempoFit f = tempo_fit(DanceClip{ "x", 97.0f, 8, 0 }, bpm);
        CHECK(f.ok);
        CHECK(f.ratio <= kTempoSlack);
        CHECK(f.ratio >= 1.0f / kTempoSlack);
    }
    // every track of the evening has dances enough
    for (float bpm : { 83.3333f, 107.1429f, 117.1875f, 123.4568f, 71.4286f }) {
        int ok = 0;
        for (const DanceClip& c : kDances) ok += tempo_fit(c, bpm).ok ? 1 : 0;
        CHECK(ok == kDanceCount);
    }
}

TEST_CASE("the bar's dancers: neighbours differ, moves change on bar lines, the programme sets how hard", "[barcrowd]") {
    std::vector<Dancer> d;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 6; ++c) d.push_back({ uint32_t(100 + r * 6 + c), float(c) * 1.15f, float(r) * 1.1f });
    const int n = int(d.size());
    std::vector<DanceNow> out(static_cast<size_t>(n)), was(static_cast<size_t>(n));
    int changes = 0;
    for (int slot : { 2, 3, 4 }) {
        const float bpm = slot == 2 ? 107.1429f : slot == 3 ? 117.1875f : 123.4568f;
        for (double b = 0.0; b < 128.0; b += 0.25) {
            assign_dances(d.data(), n, b, bpm, slot, out.data());
            for (int i = 0; i < n; ++i) {
                REQUIRE(out[size_t(i)].clip >= 0);
                const DanceClip& c = kDances[out[size_t(i)].clip];
                CHECK(out[size_t(i)].time >= 0.0f);
                CHECK(out[size_t(i)].time < float(c.beats) * kClipBeat + 1e-3f);
                CHECK(tempo_fit(c, bpm).ok);
                for (int j = 0; j < n; ++j) {
                    if (j == i) continue;
                    const float dx = d[size_t(i)].x - d[size_t(j)].x, dz = d[size_t(i)].z - d[size_t(j)].z;
                    if (dx * dx + dz * dz < kNeighbour * kNeighbour) CHECK(out[size_t(i)].clip != out[size_t(j)].clip);
                }
                // (a change of dance only at a bar line - the lag is under a tenth of a beat)
                const double in_bar = b - 4.0 * std::floor(b / 4.0);
                if (b > 0.0 && in_bar > 0.3 && was[size_t(i)].clip != out[size_t(i)].clip) FAIL("dancer " << i << " changed in the middle of a bar at beat " << b);
                if (b > 0.0 && was[size_t(i)].clip != out[size_t(i)].clip) ++changes;
            }
            was = out;
        }
    }
    CHECK(changes > n * 3);      // (moves change every few bars)
    // closing: only the calm ones; the warm-up: nothing of the peak
    for (double b = 0.0; b < 256.0; b += 1.0) {
        assign_dances(d.data(), n, b, 71.4286f, 5, out.data());
        for (int i = 0; i < n; ++i) if (out[size_t(i)].clip >= 0) CHECK(kDances[out[size_t(i)].clip].level == 0);
        assign_dances(d.data(), n, b, 83.3333f, 1, out.data());
        for (int i = 0; i < n; ++i) if (out[size_t(i)].clip >= 0) CHECK(kDances[out[size_t(i)].clip].level < 2);
    }
}

TEST_CASE("the bar's dancers: the clip runs with the beat - half a second of clip a beat times the tempo's multiplier", "[barcrowd]") {
    const Dancer one{ 7u, 0.0f, 0.0f };
    DanceNow a, b;
    int checked = 0;
    for (double beat = 0.0; beat < 200.0; beat += 0.37) {
        assign_dances(&one, 1, beat, 117.1875f, 3, &a);
        assign_dances(&one, 1, beat + 0.1, 117.1875f, 3, &b);
        if (a.clip != b.clip || a.phrase != b.phrase) continue;
        const DanceClip& c = kDances[a.clip];
        const float len = float(c.beats) * kClipBeat;
        float dt = b.time - a.time;
        if (dt < 0.0f) dt += len;
        CHECK(std::fabs(dt - 0.1f * kClipBeat * tempo_fit(c, 117.1875f).mult) < 1e-3f);
        ++checked;
    }
    CHECK(checked > 100);
}

TEST_CASE("the bar's groups: a ring faces its middle, one talks at a time, the others look at him", "[barcrowd]") {
    std::vector<Member> m;
    for (int i = 0; i < 4; ++i) {
        Member x; x.who = uint32_t(40 + i); x.x = 10.0f + std::cos(float(i) * 1.5708f) * 0.8f; x.z = 5.0f + std::sin(float(i) * 1.5708f) * 0.8f; x.cup = i < 3;
        m.push_back(x);
    }
    Member far; far.who = 99; far.x = 30.0f; far.z = 5.0f; m.push_back(far);
    std::vector<Role> r(m.size());
    std::set<int> talkers;
    bool toast = false, laugh = false;
    for (double t = 0.0; t < 120.0; t += 0.5) {
        plan_groups(m.data(), int(m.size()), t, r.data());
        CHECK(r[4].doing == Doing::Alone);
        int talk = 0, tal = -1;
        for (int i = 0; i < 4; ++i) {
            CHECK(r[size_t(i)].group == r[0].group);
            CHECK(r[size_t(i)].face);
            CHECK(std::fabs(r[size_t(i)].face_x - 10.0f) < 1e-3f);
            CHECK(std::fabs(r[size_t(i)].face_z - 5.0f) < 1e-3f);
            if (r[size_t(i)].doing == Doing::Talk) { ++talk; tal = i; }
            if (r[size_t(i)].doing == Doing::Toast) { toast = true; CHECK(m[size_t(i)].cup); }
            if (r[size_t(i)].doing == Doing::Laugh) laugh = true;
        }
        CHECK(talk <= 1);
        if (tal >= 0) {
            talkers.insert(tal);
            for (int i = 0; i < 4; ++i)
                if (i != tal && (r[size_t(i)].doing == Doing::Listen || r[size_t(i)].doing == Doing::Sip || r[size_t(i)].doing == Doing::Laugh)) CHECK(r[size_t(i)].look == tal);
        }
    }
    CHECK(talkers.size() >= 3);      // (turns go round)
    CHECK(toast);
    CHECK(laugh);
}

TEST_CASE("the bar's groups: who has just joined greets the nearest one, and the two face each other", "[barcrowd]") {
    std::vector<Member> m(3);
    m[0].who = 5; m[0].x = 0.0f; m[0].z = 0.0f;
    m[1].who = 6; m[1].x = 1.0f; m[1].z = 0.0f;
    m[2].who = 7; m[2].x = 0.5f; m[2].z = 0.95f; m[2].stood = 1.0f;      // (he has just come)
    std::vector<Role> r(3);
    plan_groups(m.data(), 3, 12.0, r.data());
    CHECK((r[2].doing == Doing::Handshake || r[2].doing == Doing::Hug));
    const int p = r[2].look;
    REQUIRE((p == 0 || p == 1));
    CHECK(r[size_t(p)].doing == r[2].doing);
    CHECK(r[size_t(p)].look == 2);
    CHECK(std::fabs(r[2].face_x - m[size_t(p)].x) < 1e-4f);
    CHECK(std::fabs(r[size_t(p)].face_x - m[2].x) < 1e-4f);
    CHECK(std::fabs(r[2].t - 1.0f) < 1e-4f);
    // once he has stood a while, no more greeting
    m[2].stood = 10.0f;
    plan_groups(m.data(), 3, 12.0, r.data());
    for (const Role& x : r) CHECK((x.doing != Doing::Handshake && x.doing != Doing::Hug));
}
