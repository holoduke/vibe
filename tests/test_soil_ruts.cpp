// [ruts 2026-12-05] Tyre ruts that are drawn and felt (engine/soil_tracks.h, engine/soil_field.h; docs/ARCHITECTURE.md
// "Ruts that are felt"): the depth per kind of ground, the berm's shape, one field for the picture and the wheels (the GPU's
// sums worked through here from the very halves it reads), the same field on two machines, the cost.
#include "engine/soil_field.h"
#include "engine/physics_world.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <chrono>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

using namespace vibe;
using namespace vibe::soil_tracks;

namespace {

// A car's two wheel lines (0.78 m either side of x(z)) driven along z from z0 to z1 at `speed` m/s and `fps` frames a
// second, stamped as grass_trail.cpp does (each frame a capsule back along the frame's move). `path`: the car's middle
// across (x at z). `seen`: the place each frame as another machine sees it (default: the true one).
using PathFn = std::function<float(float)>;
void drive(Field& F, const PathFn& path, float z0, float z1, float speed, float fps, Ground g, double& t,
           const std::function<glm::vec2(glm::vec2, double)>& seen = nullptr) {
    const Press pr = press_of(g, 0.0f);
    const float dt = 1.0f / fps;
    glm::vec2 prev[2];
    bool have = false;
    for (float z = z0; z <= z1 + 1e-4f; z += speed * dt, t += dt) {
        std::vector<StampIn> st;
        for (int k = 0; k < 2; ++k) {
            glm::vec2 p(path(z) + (k ? 0.78f : -0.78f), z);
            if (seen) p = seen(p, t);
            if (have) st.push_back({ glm::vec4(p, p - prev[k]), glm::vec4(0.15f, 0.10f, pr.press, pr.cap) });
            prev[k] = p;
        }
        have = true;
        F.stamp(st.data(), st.size(), t);
    }
}
void drive_straight(Field& F, float x, int passes, Ground g, float speed = 15.0f, float fps = 120.0f) {
    double t = 0.0;
    for (int n = 0; n < passes; ++n) drive(F, [x](float) { return x; }, 0.0f, 20.0f, speed, fps, g, t);
}
// The drop from the highest berm to the floor across the right wheel's line at z (m).
float drop_at(Field& F, float x, float z) {
    float floor_h = 1e9f, top = -1e9f;
    for (float dx = -0.6f; dx <= 0.6f; dx += 0.01f) {
        float h; glm::vec2 s;
        F.height(x + 0.78f + dx, z, h, s);
        if (std::abs(dx) < 0.05f) floor_h = std::min(floor_h, h);
        top = std::max(top, h);
    }
    return top - floor_h;
}
float felt(Field& F, float x, float z) { float h; glm::vec2 s; F.height(x, z, h, s); return h; }

// WHAT THE GPU DRAWS, worked through as its shaders do from the buffer the CPU writes (track_stamp.comp: the halves, the
// depth spread across within the window, stored as a half; track_rim.comp: spread along, the berm, stored as a half;
// terrain_rm_pebbles.glsl track_soil: the linear filter with 8 bits of sub-texel weight; terrain_rm_main_light.glsl: the
// height to the displacement divided by its growth with distance, its G-buffer byte of 10 bits over 0.3 of 0.2 m, and the
// pass's growth again).
struct GpuEmu {
    const std::vector<uint16_t>& buf; int N; int wi, wj;
    float wear(int i, int j) const {
        if (i < wi || j < wj || i >= wi + N || j >= wj + N) return 0.0f;
        return glm::unpackHalf1x16(buf[size_t(j & (N - 1)) * size_t(N) + size_t(i & (N - 1))]);
    }
    static float gw(int u) { const float x = float(u) * kFineTexel / kBermSigma; return std::exp(-0.5f * x * x); }
    float bx(int i, int j) const {
        float gs = 0.0f, s = 0.0f;
        for (int u = -kBermR; u <= kBermR; ++u) gs += gw(u);
        for (int u = -kBermR; u <= kBermR; ++u) { if (i + u < wi || i + u >= wi + N) continue; s += gw(u) * soil_depth(wear(i + u, j)); }
        return half_round(s / gs);
    }
    float relief(int i, int j) const {
        float gs = 0.0f, b = 0.0f;
        for (int v = -kBermR; v <= kBermR; ++v) gs += gw(v);
        for (int v = -kBermR; v <= kBermR; ++v) { if (j + v < wj || j + v >= wj + N) continue; b += gw(v) * bx(i, j + v); }
        return half_round(kBermGain * std::max(b / gs - soil_depth(wear(i, j)), 0.0f));
    }
    float sample(float x, float z) const {
        const float fx = x / kFineTexel - 0.5f, fz = z / kFineTexel - 0.5f;
        const int i0 = int(std::floor(fx)), j0 = int(std::floor(fz));
        const float ax = std::round((fx - float(i0)) * 256.0f) / 256.0f, az = std::round((fz - float(j0)) * 256.0f) / 256.0f;
        const float a = relief(i0, j0) + (relief(i0 + 1, j0) - relief(i0, j0)) * ax;
        const float b = relief(i0, j0 + 1) + (relief(i0 + 1, j0 + 1) - relief(i0, j0 + 1)) * ax;
        return a + (b - a) * az;
    }
    // the height the screen-space displacement moves the pixel by, `t` metres from the eye (the material's own relief 0)
    static float drawn(float hgt, float t) {
        const float amp = 1.0f + 4.0f * std::clamp(t * 0.01f, 0.0f, 1.0f);
        const float h = std::clamp(hgt / amp, 0.006f * 0.20f, 0.20f);
        const float q = std::round(0.3f * h / 0.20f * 1023.0f) / 1023.0f / 0.3f * 0.20f;      // (outGBuffer1.b: 0.7 + 0.3 h / kGndSsdmMax, 10 bits)
        return q * amp - 0.006f * 0.20f * amp;                                                    // (less the floor every ground pixel gets)
    }
};

}  // namespace

TEST_CASE("ruts: depth by the kind of ground after 1, 3 and 10 passes", "[ruts]") {
    struct K { Ground g; const char* name; float one_lo, one_hi, ten_lo, ten_hi; };
    const K ks[] = { { Ground::Loose, "loose (race track)", 0.020f, 0.030f, 0.080f, 0.090f },
                     { Ground::Firm,  "firm (haul road)",   0.007f, 0.013f, 0.025f, 0.032f },
                     { Ground::Field, "field (grass)",      0.012f, 0.020f, 0.033f, 0.036f } };
    for (const K& k : ks) {
        const Press p = press_of(k.g, 0.0f);
        float w = 0.0f, d[11] = {};
        for (int n = 1; n <= 10; ++n) { w = wear_add(w, p.press, p.cap, 1.0f); d[n] = soil_depth(w); }
        std::printf("[ruts] %-20s pressed after 1 / 3 / 10 passes: %.1f / %.1f / %.1f cm\n", k.name, d[1] * 100.0, d[3] * 100.0, d[10] * 100.0);
        REQUIRE(d[1] >= k.one_lo); REQUIRE(d[1] <= k.one_hi);
        REQUIRE(d[10] >= k.ten_lo); REQUIRE(d[10] <= k.ten_hi);
        REQUIRE(d[3] > d[1]);
    }
    // mud: deeper, wetter ground presses more
    const Press dry = press_of(Ground::Loose, 0.0f), mud = press_of(Ground::Loose, 1.0f);
    REQUIRE(mud.press > dry.press);
    REQUIRE(soil_depth(mud.cap) > soil_depth(dry.cap) + 0.02f);
    std::printf("[ruts] mud (loose, wet): first pass %.1f cm, most %.1f cm pressed\n", soil_depth(mud.press) * 100.0, soil_depth(mud.cap) * 100.0);
    REQUIRE(press_of(Ground::Hard, 1.0f).press == 0.0f);
    // the kinds by what the place is
    REQUIRE(ground_kind(true, true, 0.92f) == Ground::Hard);
    REQUIRE(ground_kind(false, true, 0.92f) == Ground::Loose);
    REQUIRE(ground_kind(false, true, 0.33f) == Ground::Loose);
    REQUIRE(ground_kind(false, true, 0.47f) == Ground::Firm);
    REQUIRE(ground_kind(false, false, 1.0f) == Ground::Field);
}

TEST_CASE("ruts: the drawn shape - a floor at the old ground, the berm about as high as the rut is deep", "[ruts]") {
    struct K { Ground g; const char* name; float one_lo, one_hi, ten_lo, ten_hi; };
    const K ks[] = { { Ground::Loose, "loose (race track)", 0.018f, 0.030f, 0.085f, 0.115f },
                     { Ground::Firm,  "firm (haul road)",   0.006f, 0.013f, 0.022f, 0.040f },
                     { Ground::Field, "field (grass)",      0.011f, 0.020f, 0.030f, 0.050f } };
    for (const K& k : ks) {
        float got[11] = {};
        for (int passes : { 1, 3, 10 }) {
            Field F;
            drive_straight(F, 0.0f, passes, k.g);
            got[passes] = drop_at(F, 0.0f, 10.0f);
            REQUIRE(felt(F, 0.78f, 10.0f) < 0.15f * got[passes]);     // (the floor: at the old ground)
            REQUIRE(felt(F, 5.0f, 10.0f) == 0.0f);                    // (untouched ground: 0)
            if (k.g == Ground::Loose && passes == 10) {
                std::printf("[ruts] loose, 10 passes, across the right wheel's line (cm, every 5 cm):");
                for (float dx = -0.80f; dx <= 0.801f; dx += 0.05f) std::printf(" %.1f", felt(F, 0.78f + dx, 10.0f) * 100.0);
                std::printf("\n");
            }
        }
        std::printf("[ruts] %-20s DRAWN berm to floor after 1 / 3 / 10 passes: %.1f / %.1f / %.1f cm\n", k.name, got[1] * 100.0, got[3] * 100.0, got[10] * 100.0);
        REQUIRE(got[1] >= k.one_lo); REQUIRE(got[1] <= k.one_hi);
        REQUIRE(got[10] >= k.ten_lo); REQUIRE(got[10] <= k.ten_hi);
        REQUIRE(got[3] > got[1]);
    }
}

TEST_CASE("ruts: a pass presses the same at any speed and frame rate", "[ruts]") {
    Field ref;
    drive_straight(ref, 0.0f, 2, Ground::Loose, 15.0f, 120.0f);
    struct R { float v, fps; };
    for (R r : { R{ 3.0f, 30.0f }, R{ 8.0f, 60.0f }, R{ 30.0f, 144.0f }, R{ 30.0f, 240.0f }, R{ 40.0f, 30.0f } }) {
        Field F;
        drive_straight(F, 0.0f, 2, Ground::Loose, r.v, r.fps);
        float worst = 0.0f;
        for (float x = -1.2f; x <= 1.2f; x += 0.013f) worst = std::max(worst, std::abs(felt(F, x, 10.0f) - felt(ref, x, 10.0f)));
        INFO(r.v << " m/s at " << r.fps << " fps: " << worst * 1000.0f << " mm");
        REQUIRE(worst < 0.002f);
    }
}

TEST_CASE("ruts: what is drawn is what is felt - the GPU's sums from the very halves it reads", "[ruts]") {
    Field F;
    double t = 0.0;
    // five laps' worth over a wandering line, the racing line a little different each time
    for (int n = 0; n < 5; ++n)
        drive(F, [n](float z) { return 0.25f * std::sin(z * 0.21f + float(n)) + 0.05f * float(n); }, 0.0f, 30.0f, 18.0f, 120.0f, Ground::Loose, t);
    const int N = 1024;
    std::vector<uint16_t> buf(size_t(N) * N, 0);
    const int wi = -400, wj = -300;          // (a window round the ruts, its corner anywhere)
    F.sync_window(buf.data(), N, wi, wj);
    GpuEmu G{ buf, N, wi, wj };
    float worst_relief = 0.0f, worst_drawn = 0.0f, deepest = 0.0f;
    for (float z = 5.0f; z <= 25.0f; z += 0.37f)
        for (float x = -1.6f; x <= 1.6f; x += 0.011f) {
            const float h_cpu = felt(F, x, z), h_gpu = G.sample(x, z);
            worst_relief = std::max(worst_relief, std::abs(h_cpu - h_gpu));
            deepest = std::max(deepest, h_cpu);
            // the wheel: a ray straight down onto flat ground meets it raised by the relief (PhysicsWorld::relief_on_hit)
            PhysicsWorld::GroundRelief rel = [&F](float px, float pz, float& h, glm::vec2& s) { return F.height(px, pz, h, s); };
            float tr = 1.0f; glm::vec3 n(0.0f, 1.0f, 0.0f);
            PhysicsWorld::relief_on_hit(rel, glm::vec3(x, 1.0f, z), glm::vec3(0.0f, -1.0f, 0.0f), tr, n);
            const float wheel = 1.0f - tr;
            for (float eye : { 3.0f, 8.0f, 25.0f })
                worst_drawn = std::max(worst_drawn, std::abs(GpuEmu::drawn(h_gpu, eye) - wheel));
        }
    std::printf("[ruts] drawn vs felt over 5 laps' ruts (berms to %.1f cm): relief %.3f mm apart at most; with the displacement's "
                "byte and its growth with distance %.2f mm\n", deepest * 100.0, worst_relief * 1000.0, worst_drawn * 1000.0);
    REQUIRE(deepest > 0.05f);
    REQUIRE(worst_relief < 0.0005f);
    REQUIRE(worst_drawn < 0.01f);          // (the owner's limit: 1 cm; in fact under 4 mm)
    REQUIRE(worst_drawn < 0.004f);
}

TEST_CASE("ruts: the wheel is tugged into the groove and lifted by the berm", "[ruts]") {
    Field F;
    drive_straight(F, 0.0f, 5, Ground::Loose);
    PhysicsWorld::GroundRelief rel = [&F](float px, float pz, float& h, glm::vec2& s) { return F.height(px, pz, h, s); };
    std::printf("[ruts] a wheel beside the groove's middle (5 passes, loose): off-centre, lift, the ground's push toward the middle (share of the wheel's load)\n");
    float push6 = 0.0f;
    for (float off : { 0.03f, 0.06f, 0.09f, 0.12f, 0.15f, 0.18f, 0.22f }) {
        float t = 1.0f; glm::vec3 n(0.0f, 1.0f, 0.0f);
        PhysicsWorld::relief_on_hit(rel, glm::vec3(0.78f + off, 1.0f, 10.0f), glm::vec3(0.0f, -1.0f, 0.0f), t, n);
        const float push = -n.x / std::max(n.y, 1e-3f);       // (lateral force / load on the plane the wheel stands on)
        std::printf("[ruts]   %4.0f cm: lift %.1f cm, push %+.2f\n", off * 100.0, (1.0f - t) * 100.0, push);
        if (off == 0.15f) push6 = push;
        if (off >= 0.12f && off <= 0.15f) REQUIRE(n.x < 0.0f);      // (on the groove's wall the normal leans back toward its floor)
    }
    REQUIRE(push6 > 0.05f);
    // and the same on the other side, mirrored
    float t = 1.0f; glm::vec3 n(0.0f, 1.0f, 0.0f);
    PhysicsWorld::relief_on_hit(rel, glm::vec3(0.78f - 0.13f, 1.0f, 10.0f), glm::vec3(0.0f, -1.0f, 0.0f), t, n);
    REQUIRE(n.x > 0.0f);
    // a wall or a kerb's face is not laid over (only ground: n.y >= 0.3)
    t = 1.0f; n = glm::vec3(1.0f, 0.0f, 0.0f);
    REQUIRE(!PhysicsWorld::relief_on_hit(rel, glm::vec3(0.9f, 1.0f, 10.0f), glm::vec3(0.0f, -1.0f, 0.0f), t, n));
}

TEST_CASE("ruts: two machines that saw the same cars have the same ruts (replication)", "[ruts]") {
    // Machine A drives (its own car, 120 frames a second); machine B sees A's car from the network: snapshots 20 times a
    // second, drawn in between by straight lines, its own frames at 60 a second, each place off by up to 3 mm. Three laps of a
    // wandering line. No ruts are sent: each machine stamps what it saw (soil_field.h "the same on every machine").
    auto path = [](float z) { return 1.5f * std::sin(z * 0.08f); };
    const float speed = 20.0f;
    Field A, B;
    double ta = 0.0, tb = 0.0;
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> U(-0.003f, 0.003f);
    for (int lap = 0; lap < 3; ++lap) {
        const double lap_t0 = tb;
        drive(A, path, 0.0f, 60.0f, speed, 120.0f, Ground::Loose, ta);
        // B: the place at time t from the snapshots (every 50 ms) between which it lies, then the noise
        auto seen = [&](glm::vec2 p, double t) {
            const double rel = t - lap_t0, s0 = std::floor(rel / 0.05) * 0.05, s1 = s0 + 0.05;
            const float z0 = float(s0) * speed, z1 = float(s1) * speed, a = float((rel - s0) / 0.05);
            const float side = p.x - path(p.y);         // (the wheel's offset from the middle)
            const float x0 = path(z0) + side, x1 = path(z1) + side;
            return glm::vec2(x0 + (x1 - x0) * a + U(rng), z0 + (z1 - z0) * a + U(rng));
        };
        drive(B, path, 0.0f, 60.0f, speed, 60.0f, Ground::Loose, tb, seen);
    }
    float worst = 0.0f, deepest = 0.0f;
    double sum = 0.0; int cnt = 0;
    for (float z = 5.0f; z <= 55.0f; z += 0.29f)
        for (float x = -4.0f; x <= 4.0f; x += 0.013f) {
            const float a = felt(A, x, z), b = felt(B, x, z);
            worst = std::max(worst, std::abs(a - b)); deepest = std::max(deepest, a);
            if (a > 0.002f || b > 0.002f) { sum += std::abs(a - b); ++cnt; }
        }
    std::printf("[ruts] replication: 3 laps, berms to %.1f cm; the two machines' ground apart by %.1f mm at most, %.2f mm on average over the ruts\n",
                deepest * 100.0, worst * 1000.0, cnt ? sum / cnt * 1000.0 : 0.0);
    REQUIRE(deepest > 0.04f);
    REQUIRE(worst < 0.01f);
}

TEST_CASE("ruts: the window the GPU reads holds the field, wherever it has moved", "[ruts]") {
    Field F;
    drive_straight(F, 0.0f, 3, Ground::Loose);
    const int N = 256;                        // (a small window: the same code as the game's 1024)
    std::vector<uint16_t> buf(size_t(N) * N, 0xFFFF);
    int wi = -100, wj = -40;
    REQUIRE(F.sync_window(buf.data(), N, wi, wj) == size_t(N) * N);       // (the first time: all of it)
    auto check = [&] {
        for (int j = wj; j < wj + N; ++j)
            for (int i = wi; i < wi + N; ++i)
                if (buf[size_t(j & (N - 1)) * N + size_t(i & (N - 1))] != glm::packHalf1x16(F.wear(i, j))) return false;
        return true;
    };
    REQUIRE(check());
    // moved, more ruts, a fade step, moved back: only what changed is written, and it all agrees
    wi += 37; wj -= 12;
    size_t wrote = F.sync_window(buf.data(), N, wi, wj);
    REQUIRE(wrote < size_t(N) * N / 4);
    REQUIRE(check());
    double t = 100.0;
    drive(F, [](float) { return 1.0f; }, 0.0f, 10.0f, 10.0f, 60.0f, Ground::Field, t);
    F.sync_window(buf.data(), N, wi, wj);
    REQUIRE(check());
    const float before = F.wear(int(0.78f / kFineTexel), int(10.0f / kFineTexel));
    F.fade(0.99f, 106.0);
    F.sync_window(buf.data(), N, wi, wj);
    REQUIRE(check());
    REQUIRE(F.wear(int(0.78f / kFineTexel), int(10.0f / kFineTexel)) == Catch::Approx(before * 0.99f).epsilon(1e-5));
    wi -= 300;                               // (a jump: written whole)
    REQUIRE(F.sync_window(buf.data(), N, wi, wj) == size_t(N) * N);
    REQUIRE(check());
}

TEST_CASE("ruts: what the field costs - a lap's memory, the stamps a frame, the wheels a physics step", "[ruts]") {
    // a lap of a 380 m loop (the race track's size), driven at 20 m/s and 120 frames a second by one car's four wheels
    Field F;
    const float R = 60.0f, v = 20.0f, dt = 1.0f / 120.0f;
    const Press pr = press_of(Ground::Loose, 0.0f);
    glm::vec2 prev[4];
    double stamp_us = 0.0; int frames = 0;
    for (float s = 0.0f; s < 2.0f * 3.14159265f * R; s += v * dt, ++frames) {
        const float a = s / R;
        const glm::vec2 c(R * std::cos(a), R * std::sin(a)), fw(-std::sin(a), std::cos(a)), rt(-fw.y, fw.x);
        std::vector<StampIn> st;
        for (int k = 0; k < 4; ++k) {
            const glm::vec2 p = c + fw * ((k < 2) ? 1.3f : -1.3f) + rt * ((k & 1) ? 0.78f : -0.78f);
            if (frames > 0) st.push_back({ glm::vec4(p, p - prev[k]), glm::vec4(0.15f, 0.10f, pr.press, pr.cap) });
            prev[k] = p;
        }
        const auto q0 = std::chrono::steady_clock::now();
        F.stamp(st.data(), st.size(), double(frames) * dt);
        stamp_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - q0).count();
    }
    // the wheels: four height questions a physics step, along the lap
    const auto q0 = std::chrono::steady_clock::now();
    int asks = 0; float sink = 0.0f;
    for (float a = 0.0f; a < 6.283f; a += 0.002f)
        for (int k = 0; k < 4; ++k) { float h; glm::vec2 sl; F.height(R * std::cos(a) + 0.03f * float(k), R * std::sin(a), h, sl); sink += h; ++asks; }
    const double ask_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - q0).count() / double(asks);
    std::printf("[ruts] cost: a %.0f m lap of one car = %zu chunks, %.1f MB; stamping %.1f us a frame (4 wheels); a wheel's height %.1f us (%.3f ms a 120 Hz step of 4 wheels)\n",
                double(2.0f * 3.14159265f * R), F.chunks(), double(F.bytes()) / 1048576.0, stamp_us / frames, ask_us, ask_us * 4.0 / 1000.0);
    REQUIRE(sink > 0.0f);
    REQUIRE(F.bytes() < size_t(16) << 20);
    REQUIRE(ask_us * 4.0 < 1000.0);
}

// [2026-12-06] A stamp costs its length, not its box: a frame's move of a fast body on a slant (300 m: a hitch frame of
// something quick) was every texel of the box round it - 23 million - and the player in free flight made kilometres of it.
TEST_CASE("ruts: a long slanted stamp costs its length, and presses what a short one does", "[ruts]") {
    const Press pr = press_of(Ground::Field, 0.0f);
    Field F;
    const glm::vec2 a(210.0f, 215.0f), back(210.0f, 215.0f);       // from (0, 0) to a
    const StampIn s{ glm::vec4(a, back), glm::vec4(0.15f, 0.10f, pr.press, pr.cap) };
    const auto t0 = std::chrono::steady_clock::now();
    F.stamp(&s, 1, 1.0);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[ruts] a 300 m slanted stamp: %.2f ms, %zu chunks\n", ms, F.chunks());
    REQUIRE(ms < 50.0);                                            // (the whole box took seconds)
    auto tex = [](float v) { return int(std::floor(v / kFineTexel)); };
    const glm::vec2 mid = 0.5f * a, dir = glm::normalize(a), side(-dir.y, dir.x);
    REQUIRE(F.wear(tex(mid.x), tex(mid.y)) > 0.5f * pr.press);                                          // under the line: a pass
    REQUIRE(F.wear(tex(mid.x), tex(mid.y)) <= pr.press);
    REQUIRE(F.wear(tex(mid.x + side.x * 0.5f), tex(mid.y + side.y * 0.5f)) == 0.0f);                    // half a metre beside it: none
    // every texel within the radius is pressed: across the line at a quarter of the way, no gap
    const glm::vec2 q = 0.25f * a;
    for (float d = -0.08f; d <= 0.08f; d += 0.04f) REQUIRE(F.wear(tex(q.x + side.x * d), tex(q.y + side.y * d)) > 0.0f);
}
