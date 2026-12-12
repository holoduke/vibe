// A live engine (live_engine.h). This file is the only one that sees the simulator's headers.
#include "engine/live_engine.h"

#ifndef VIBE_LIVE_ENGINE

namespace vibe {
struct LiveEngine::Impl {};
LiveEngine::LiveEngine() = default;
LiveEngine::~LiveEngine() = default;
bool LiveEngine::available() { return false; }
std::unique_ptr<LiveEngine> LiveEngine::create(const std::string&) { return nullptr; }
bool LiveEngine::ready() const { return false; }
bool LiveEngine::failed() const { return true; }
void LiveEngine::drive(float, float) {}
void LiveEngine::control(const Control&) {}
void LiveEngine::set_priority(bool) {}
void LiveEngine::fresh() {}
size_t LiveEngine::read(float*, size_t) { return 0; }
float LiveEngine::cost() const { return 0.0f; }
float LiveEngine::rpm() const { return 0.0f; }
unsigned LiveEngine::underruns() const { return 0; }
const std::string& LiveEngine::info() const { static const std::string s; return s; }
}  // namespace vibe

#else

#include "engine/car_voice.h"

#include "scripting/include/compiler.h"
#include "include/simulator.h"
#include "include/engine.h"
#include "include/vehicle.h"
#include "include/transmission.h"
#include "include/exhaust_system.h"
#include "include/impulse_response.h"
#include "include/ignition_module.h"
#include "include/intake.h"
#include "include/units.h"

#include <immintrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace vibe {

namespace {

// (the simulator's script compiler keeps what it made in one static: one script at a time)
std::mutex g_compile;

bool read_wav16(const std::string& path, std::vector<int16_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<char> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 44 || std::memcmp(d.data(), "RIFF", 4) != 0) return false;
    size_t at = 12;
    int channels = 1, bits = 16;
    while (at + 8 <= d.size()) {
        uint32_t len; std::memcpy(&len, &d[at + 4], 4);
        if (!std::memcmp(&d[at], "fmt ", 4)) {
            uint16_t ch, b; std::memcpy(&ch, &d[at + 10], 2); std::memcpy(&b, &d[at + 22], 2);
            channels = ch; bits = b;
        } else if (!std::memcmp(&d[at], "data", 4)) {
            if (bits != 16) return false;
            const size_t n = (std::min)(size_t(len), d.size() - at - 8) / 2 / size_t(channels);
            out.resize(n);
            for (size_t i = 0; i < n; ++i) std::memcpy(&out[i], &d[at + 8 + i * 2 * size_t(channels)], 2);
            return true;
        }
        at += 8 + len + (len & 1);
    }
    return false;
}

// The ring between the engine's thread (writes) and the audio thread (reads): one of each, no lock.
constexpr size_t kRing = 16384;                 // samples (a power of two): 0.37 s
constexpr size_t kAhead = 2200;                 // the engine keeps this much made ahead of the playing: 50 ms
constexpr size_t kAheadOwn = 4400;              // ... the player's own car: 100 ms (a late frame of the game or a busy core does not starve it)
constexpr size_t kFreshKeep = 2048;             // fresh(): what is kept of what was made ahead (46 ms: the engine catches up meanwhile)

// The limiter's bounce (Control::limiter): the spark cut this long, then on this long; the crank falls
// back by this share of its speed through a cut and climbs again.
constexpr double kLimitCutS = 0.028, kLimitFireS = 0.042, kLimitDrop = 0.035;
constexpr float  kPopsPerS = 14.0f;             // over-run pops a second at Control::pops = 1
constexpr float  kPopLevel = 22.0f;             // a pop's pressure against the exhaust's running RMS (before the exhaust's response)
constexpr float  kIntakeShare = 0.6f;           // the intake's RMS against the exhaust's (followed over kIntakeFollowS)
constexpr float  kIntakeFollowS = 2.0f;
// THE QUIET END LIFTED (2026-12-12): the simulated idle comes out 30 dB under full load (the estate: -48 against
// -18 dBFS at the driver) - an idling engine was under the wind. Under kLiftFromDb (the engine's own RMS, followed
// over 0.3 s) its level is raised by kLiftRatio of the shortfall, at most kLiftMaxDb: full load is untouched,
// the idle comes up about 11 dB. (Measured with VIBE_LOG_WORLD_SOUND's OUT column.)
constexpr float  kLiftFromDb = -18.0f, kLiftRatio = 0.75f, kLiftMaxDb = 12.0f;
// The limiter's cut heard: the simulated cylinders still pump air with the spark off, and the leveller makes up the
// loss within a few milliseconds - measured, the bounce did not show in the sound at all (20 ms RMS flat to 1 dB).
// So through a limiter's cut the exhaust is also taken down by this share (followed over 3 ms).
constexpr float  kLimitDuck = 0.6f;

// A short wait that is as short as asked. (std::this_thread::sleep_for on Windows waits for the
// system timer's tick - 15.6 ms unless the process asked for finer: a 0.6 ms nap between steps was
// 15 ms, and an engine that makes 12 ms of sound a step fell behind the playing.) A high-resolution
// waitable timer, one a thread.
void nap_us(int us) {
#ifdef _WIN32
    thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    if (timer) {
        LARGE_INTEGER due; due.QuadPart = -10LL * us;        // (relative, in 100 ns)
        if (SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) { WaitForSingleObject(timer, INFINITE); return; }
    }
#endif
    std::this_thread::sleep_for(std::chrono::microseconds(us));
}

// The CPU time a thread has used (s; user + kernel). What a live engine costs is measured by it: the time it
// worked, not the time it waited.
double thread_cpu_s(void* native) {
#ifdef _WIN32
    FILETIME c, e, k, u;
    if (!native || !GetThreadTimes(static_cast<HANDLE>(native), &c, &e, &k, &u)) return 0.0;
    auto s = [](const FILETIME& t) { return double((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 1.0e-7; };
    return s(k) + s(u);
#else
    (void)native; return 0.0;
#endif
}

// A thread's priority (Windows; elsewhere nothing): the player's own engine above the game's
// workers, so that a busy frame takes the time from them and not from what is heard.
void thread_priority(void* native, bool high) {
#ifdef _WIN32
    if (native) SetThreadPriority(static_cast<HANDLE>(native), high ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_NORMAL);
#else
    (void)native; (void)high;
#endif
}

// THE EXHAUST'S RESPONSE as one dot product a sample: the input is written twice into a buffer twice
// as long (at p and p + N), so the last N inputs always lie in one run from p - the product is one
// loop over contiguous memory, four AVX accumulators of eight. (The simulator's own filter is the
// same sum in two loops with a modulo, one multiply-add at a time.)
struct FastConv {
    std::vector<float> h, buf;
    int n = 0, p = 0;
    void init(const std::vector<float>& ir) {
        n = int((ir.size() + 31) / 32 * 32);
        if (n == 0) n = 32;
        h.assign(size_t(n), 0.0f); std::copy(ir.begin(), ir.end(), h.begin());
        buf.assign(size_t(2 * n), 0.0f); p = 0;
    }
    float run(float x) {
        p = (p == 0 ? n : p) - 1;
        buf[size_t(p)] = x; buf[size_t(p + n)] = x;
        const float* a = h.data();
        const float* b = buf.data() + p;
        __m256 s0 = _mm256_setzero_ps(), s1 = _mm256_setzero_ps(), s2 = _mm256_setzero_ps(), s3 = _mm256_setzero_ps();
        for (int k = 0; k < n; k += 32) {
            s0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + k), _mm256_loadu_ps(b + k), s0);
            s1 = _mm256_fmadd_ps(_mm256_loadu_ps(a + k + 8), _mm256_loadu_ps(b + k + 8), s1);
            s2 = _mm256_fmadd_ps(_mm256_loadu_ps(a + k + 16), _mm256_loadu_ps(b + k + 16), s2);
            s3 = _mm256_fmadd_ps(_mm256_loadu_ps(a + k + 24), _mm256_loadu_ps(b + k + 24), s3);
        }
        const __m256 s = _mm256_add_ps(_mm256_add_ps(s0, s1), _mm256_add_ps(s2, s3));
        __m128 q = _mm_add_ps(_mm256_castps256_ps128(s), _mm256_extractf128_ps(s, 1));
        q = _mm_add_ps(q, _mm_movehl_ps(q, q));
        q = _mm_add_ss(q, _mm_shuffle_ps(q, q, 1));
        return _mm_cvtss_f32(q);
    }
};

}  // namespace

struct LiveEngine::Impl {
    std::string script, info;
    std::thread thread;
    std::atomic<bool> run{ true }, ready{ false }, failed{ false };
    // the control (game thread -> engine thread)
    std::atomic<float> want_rpm{ 800.0f }, want_throttle{ 0.0f }, want_starter{ 0.0f }, want_pops{ 0.0f }, want_boost{ 0.0f }, want_cabin{ 0.0f };
    std::atomic<bool> want_spark{ true }, want_limiter{ false };
    std::atomic<uint32_t> want_blowoff{ 0 };
    std::atomic<float> cost{ 0.0f }, rpm{ 0.0f };
    std::atomic<unsigned> underruns{ 0 };
    std::atomic<bool> prio{ false };            // the player's own car (set_priority)
    std::atomic<size_t> ahead{ kAhead };
    float ring[kRing] = {};
    std::atomic<size_t> wr{ 0 }, rd{ 0 };       // (counted on and on; the place is & (kRing - 1))
    float last = 0.0f;                          // (the audio thread's: the last sample it gave, to fade from when the ring is empty)

    void work();
};

LiveEngine::LiveEngine() : impl_(std::make_unique<Impl>()) {}

LiveEngine::~LiveEngine() {
    impl_->run = false;
    if (impl_->thread.joinable()) impl_->thread.join();
}

bool LiveEngine::available() { return true; }

std::unique_ptr<LiveEngine> LiveEngine::create(const std::string& script) {
    {
        std::ifstream f(script);
        if (!f) return nullptr;
    }
    std::unique_ptr<LiveEngine> e(new LiveEngine());
    e->impl_->script = script;
    Impl* p = e->impl_.get();
    e->impl_->thread = std::thread([p] { p->work(); });
    return e;
}

bool LiveEngine::ready() const { return impl_->ready.load(std::memory_order_relaxed); }
bool LiveEngine::failed() const { return impl_->failed.load(std::memory_order_relaxed); }
float LiveEngine::cost() const { return impl_->cost.load(std::memory_order_relaxed); }
float LiveEngine::rpm() const { return impl_->rpm.load(std::memory_order_relaxed); }
unsigned LiveEngine::underruns() const { return impl_->underruns.load(std::memory_order_relaxed); }
const std::string& LiveEngine::info() const { return impl_->info; }

void LiveEngine::set_priority(bool own) {
    impl_->prio.store(own, std::memory_order_relaxed);
    impl_->ahead.store(own ? kAheadOwn : kAhead, std::memory_order_relaxed);
}

void LiveEngine::fresh() {
    Impl& m = *impl_;
    const size_t w = m.wr.load(std::memory_order_acquire), r = m.rd.load(std::memory_order_relaxed);
    if (w - r > kFreshKeep) m.rd.store(w - kFreshKeep, std::memory_order_release);
}

void LiveEngine::drive(float rpm, float throttle) {
    Control c;
    c.rpm = rpm; c.throttle = throttle;
    c.blowoff = impl_->want_blowoff.load(std::memory_order_relaxed);
    control(c);
}

void LiveEngine::control(const Control& c) {
    Impl& m = *impl_;
    m.want_rpm.store(c.rpm, std::memory_order_relaxed);
    m.want_throttle.store(c.throttle, std::memory_order_relaxed);
    m.want_spark.store(c.spark, std::memory_order_relaxed);
    m.want_limiter.store(c.limiter, std::memory_order_relaxed);
    m.want_starter.store(c.starter, std::memory_order_relaxed);
    m.want_pops.store(c.pops, std::memory_order_relaxed);
    m.want_boost.store(c.boost, std::memory_order_relaxed);
    m.want_blowoff.store(c.blowoff, std::memory_order_relaxed);
    m.want_cabin.store(c.cabin, std::memory_order_relaxed);
}

size_t LiveEngine::read(float* out, size_t frames) {
    Impl& m = *impl_;
    const size_t rd = m.rd.load(std::memory_order_relaxed);
    const size_t have = m.wr.load(std::memory_order_acquire) - rd;
    const size_t n = (std::min)(frames, have);
    for (size_t i = 0; i < n; ++i) out[i] = m.ring[(rd + i) & (kRing - 1)];
    if (n) m.last = out[n - 1];
    if (n < frames) {       // (the engine fell behind: what is missing dies away from the last sample - no click)
        if (m.ready.load(std::memory_order_relaxed)) m.underruns.fetch_add(1, std::memory_order_relaxed);
        for (size_t i = n; i < frames; ++i) { m.last *= 0.995f; out[i] = m.last; }
    }
    m.rd.store(rd + n, std::memory_order_release);
    return frames;
}

// THE ENGINE'S THREAD.
void LiveEngine::Impl::work() {
    Engine* engine = nullptr;
    Vehicle* vehicle = nullptr;
    Transmission* transmission = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_compile);
        es_script::Compiler compiler;
        compiler.initialize("assets/engine_sim/es/", "build/engine_sim_errors.log");
        if (compiler.compile(script.c_str())) {
            const es_script::Compiler::Output output = compiler.execute();
            engine = output.engine; vehicle = output.vehicle; transmission = output.transmission;
            // (the next script starts from nothing)
            es_script::Compiler::output()->engine = nullptr;
            es_script::Compiler::output()->vehicle = nullptr;
            es_script::Compiler::output()->transmission = nullptr;
        }
        compiler.destroy();
    }
    if (!engine) { info = "the script did not compile (build/engine_sim_errors.log)"; failed = true; return; }
    if (!vehicle) {
        Vehicle::Parameters vp;
        vp.mass = units::mass(1597, units::kg); vp.diffRatio = 3.42; vp.tireRadius = units::distance(10, units::inch);
        vp.dragCoefficient = 0.25; vp.crossSectionArea = units::distance(6.0, units::foot) * units::distance(6.0, units::foot);
        vp.rollingResistance = 2000.0;
        vehicle = new Vehicle; vehicle->initialize(vp);
    }
    if (!transmission) {
        static const double gears[] = { 2.97, 2.07, 1.43, 1.00, 0.84, 0.56 };
        Transmission::Parameters tp;
        tp.GearCount = 6; tp.GearRatios = gears; tp.MaxClutchTorque = units::torque(1000.0, units::ft_lb);
        transmission = new Transmission; transmission->initialize(tp);
    }
    Simulator* sim = engine->createSimulator(vehicle, transmission);
    engine->calculateDisplacement();
    sim->setSimulationFrequency(int(engine->getSimulationFrequency()));
    // (the steps a frame are exactly the time asked for: the synthesiser's input is taken whole every frame - below)
    // VIBE_LIVE_OLD_SYNTH=1: the simulator's own synthesiser on its own thread, as before 2026-12-12 (to compare: its gaps and,
    // now that the synthesiser's thread is counted too, its cost); no intake, cabin, pops or extras then.
    static const bool old_synth = std::getenv("VIBE_LIVE_OLD_SYNTH") != nullptr;      // VIBE_LIVE_OLD_SYNTH=1: live engines through the simulator's own synthesiser thread (before 2026-12-12), to compare cost and gaps
    sim->setTargetSynthesizerLatency(old_synth ? 0.05 : 0.0);
    Synthesizer& syn = sim->synthesizer();
    Synthesizer::AudioParameters ap = syn.getAudioParameters();
    ap.inputSampleNoise = float(engine->getInitialJitter());
    ap.airNoise = float(engine->getInitialNoise());
    ap.dF_F_mix = float(engine->getInitialHighFrequencyGain());
    ap.levelerTarget = 13000.0f;        // (as the loops are baked: headroom; the game sets the loudness)
    syn.setAudioParameters(ap);
    const int chans = syn.m_inputChannelCount;
    for (int i = 0; i < chans; ++i) {
        syn.m_filters[i].airNoiseLowPass.setCutoffFrequency(ap.airNoiseFrequencyCutoff, syn.m_audioSampleRate);
        syn.m_filters[i].jitterFilter.setJitterScale(ap.inputSampleNoise);
    }
    syn.m_levelingFilter.p_target = ap.levelerTarget;
    // The exhaust systems' responses, read as the synthesiser reads them (16 bit, cut after the last
    // sample over 100, at most 10000), and grouped: systems with the same response share one convolution.
    std::vector<int> group_of(size_t((std::max)(chans, 1)), 0);
    std::vector<FastConv> conv;
    std::vector<std::string> group_key;
    for (int i = 0; i < engine->getExhaustSystemCount() && i < chans; ++i) {
        ImpulseResponse* r = engine->getExhaustSystem(i)->getImpulseResponse();
        std::vector<int16_t> ir;
        if (!read_wav16(r->getFilename(), ir)) { info = "impulse response " + r->getFilename() + " is not a 16 bit wav"; failed = true; return; }
        char key[64]; std::snprintf(key, sizeof(key), "|%g", r->getVolume());
        const std::string k = r->getFilename() + key;
        int g = -1;
        for (size_t j = 0; j < group_key.size(); ++j) if (group_key[j] == k) g = int(j);
        if (g < 0) {
            size_t len = 0;
            for (size_t s = 0; s < ir.size(); ++s) if (std::abs(ir[s]) > 100) len = s + 1;
            len = (std::min)(len, size_t(10000));
            std::vector<float> h(len);
            for (size_t s = 0; s < len; ++s) h[s] = float(r->getVolume()) * float(ir[s]) / 32767.0f;
            conv.emplace_back(); conv.back().init(h);
            group_key.push_back(k);
            g = int(conv.size()) - 1;
        }
        group_of[size_t(i)] = g;
    }
    if (conv.empty()) { conv.emplace_back(); conv.back().init({ 1.0f }); }
    if (old_synth) {
        for (int i = 0; i < engine->getExhaustSystemCount() && i < chans; ++i) {
            ImpulseResponse* r = engine->getExhaustSystem(i)->getImpulseResponse();
            std::vector<int16_t> ir;
            if (read_wav16(r->getFilename(), ir)) syn.initializeImpulseResponse(ir.data(), unsigned(ir.size()), float(r->getVolume()), i);
        }
        sim->startAudioRenderingThread();
    }
    FastConv pop_conv = conv[0];        // (the pops go through the first pipe's response, on a line of their own: not levelled away)
    const int cylinders = engine->getCylinderCount();
    {
        char b[200];
        std::snprintf(b, sizeof(b), "%d cylinders, %.1f l, red line %.0f rpm, simulated at %d Hz, %d exhaust system(s) in %zu convolution(s) of %d taps", cylinders,
                      engine->getDisplacement() / units::L, units::toRpm(engine->getRedline()), sim->getSimulationFrequency(), chans, conv.size(), conv[0].n);
        info = b;
    }
    // The crank is held at the game's speed by the dynamometer, both ways: it turns the engine
    // over from standstill (no starter) and holds it back under throttle.
    IgnitionModule* ign = engine->getIgnitionModule();
    ign->m_enabled = true;
    sim->m_starterMotor.m_enabled = false;
    sim->m_dyno.m_enabled = true;
    sim->m_dyno.m_hold = true;
    const double red = units::toRpm(engine->getRedline());

    // VIBE_LIVE_DUMP=<dir>: what this engine makes, as 16 bit mono 44.1 kHz samples without a header, to <dir>/<script's name>.<n>.raw (to measure it)
    std::FILE* dump = nullptr;
    if (const char* d = std::getenv("VIBE_LIVE_DUMP")) {
        static std::atomic<int> nth{ 0 };
        const size_t a = script.find_last_of("/\\") + 1;
        dump = std::fopen((std::string(d) + "/" + script.substr(a) + "." + std::to_string(nth.fetch_add(1)) + ".raw").c_str(), "wb");
    }
    // the sound's own state
    const float sr = float(LiveEngine::kRate);
    std::vector<float> intake_steps;            // the intake's flow, one value a simulation step (this frame)
    std::vector<uint8_t> cut_steps;             // ... whether the limiter had the spark cut in that step
    float duck = 0.0f;
    float intake_prev = 0.0f;
    std::vector<float> in_tmp, ex_tmp, pre(conv.size());
    car_voice::CabinShaper cab; cab.prepare(sr);
    car_voice::Extras extra; extra.prepare(sr);
    car_voice::Biquad airbox; airbox.band(420.0f, 1.5f, sr);
    float in_dc = 0.0f, in_gain = 0.0f, lift_ms = 1.0e-3f, lift_g = 1.0f;
    double ms_ex = 1.0e-6, ms_in = 1.0e-12;
    const float dc_a = 1.0f - std::exp(-6.2831853f * 25.0f / sr);
    const float cab_k = 1.0f - std::exp(-1.0f / (0.30f * sr));
    float pre_ms = 0.0f;                        // the exhaust's input, running mean square (a pop's scale)
    int pop_tail = 0;                           // samples the pop line still rings
    float pop_left = 0.0f; int pop_at = -1, pop_len = 0; float pop_amp = 0.0f;
    uint32_t rng = 0x2468ACE1u;
    auto noise = [&]() { rng = rng * 1664525u + 1013904223u; return float(int32_t(rng)) * (1.0f / 2147483648.0f); };
    auto u01 = [&]() { rng = rng * 1664525u + 1013904223u; return float(rng >> 8) * (1.0f / 16777216.0f); };
    uint32_t blowoff_seen = want_blowoff.load(std::memory_order_relaxed);
    double lim_t = 0.0;                         // the limiter's own clock
    double rpm_last = 800.0;                    // the dyno's speed at the end of the last frame (each frame goes smoothly to the new one)

    // A frame's sound: what the simulation wrote into the synthesiser's input this frame, taken whole.
    auto render = [&](bool keep, float rpm_now) {
        RingBuffer<float>& in0 = syn.m_inputChannels[0].data;
        const size_t n = in0.size();
        if (n == 0) { intake_steps.clear(); cut_steps.clear(); return; }
        for (int i = 0; i < chans; ++i) syn.m_inputChannels[i].data.read(n, syn.m_inputChannels[i].transferBuffer);
        for (int i = 0; i < chans; ++i) syn.m_inputChannels[i].data.removeBeginning(n);
        syn.m_inputSamplesRead = 0;
        syn.m_latency = 0;
        // the intake, from one value a step to one a sample (linear, from the last frame's last value)
        in_tmp.resize(n);
        {
            const size_t m = intake_steps.size();
            for (size_t j = 0; j < n; ++j) {
                if (m == 0) { in_tmp[j] = intake_prev; continue; }
                const float x = float(j + 1) * float(m) / float(n);      // (0 = the last frame's last value, m = this frame's last)
                const size_t i0 = size_t(x); const float f = x - float(i0);
                const float a = i0 == 0 ? intake_prev : intake_steps[(std::min)(i0 - 1, m - 1)];
                const float b = intake_steps[(std::min)(i0, m - 1)];
                in_tmp[j] = a + (b - a) * f;
            }
            if (m) intake_prev = intake_steps.back();
            intake_steps.clear();
        }
        ex_tmp.resize(n);
        const size_t mcut = cut_steps.size();
        const float duck_a = 1.0f - std::exp(-1.0f / (0.003f * sr));
        const Synthesizer::AudioParameters& P = syn.m_audioParameters;
        const float airNoise = P.airNoise, mix = P.dF_F_mix, convAmount = P.convolution;
        // the pops placed in this frame (each a few ms of pressure into the exhaust, through its response)
        const float pops = std::clamp(want_pops.load(std::memory_order_relaxed), 0.0f, 1.0f);
        pop_left += pops * kPopsPerS * float(n) / sr;
        const float starter = want_starter.load(std::memory_order_relaxed), boost = want_boost.load(std::memory_order_relaxed);
        const float cabin = std::clamp(want_cabin.load(std::memory_order_relaxed), 0.0f, 1.0f);
        if (const uint32_t b = want_blowoff.load(std::memory_order_relaxed); b != blowoff_seen) { blowoff_seen = b; extra.blowoff(std::clamp(boost * 1.4f, 0.4f, 1.0f)); }
        for (size_t s = 0; s < n; ++s) {
            // THE SIMULATOR'S CHAIN (Synthesizer::renderAudio, sample for sample), the convolution summed per response
            for (float& v : pre) v = 0.0f;
            for (int i = 0; i < chans; ++i) {
                Synthesizer::ProcessingFilters& F = syn.m_filters[i];
                const float f_in = F.jitterFilter.fast_f(syn.m_inputChannels[i].transferBuffer[s]);
                const float f_dc = F.inputDcFilter.fast_f(f_in);
                const float f = f_in - f_dc;
                const float f_p = F.derivative.f(f_in);
                const float r = syn.m_filters->airNoiseLowPass.fast_f(noise());     // (as the synthesiser does: the first channel's filter for all)
                float v_in = f_p * mix + f * (airNoise * r + (1.0f - airNoise)) * (1.0f - mix);
                if (std::fpclassify(v_in) == FP_SUBNORMAL) v_in = 0.0f;
                pre[size_t(group_of[size_t(i)])] += v_in;
            }
            float signal = 0.0f, pin = 0.0f;
            for (size_t g = 0; g < conv.size(); ++g) { signal += convAmount * conv[g].run(pre[g]) + (1.0f - convAmount) * pre[g]; pin += pre[g]; }
            pre_ms += (pin * pin - pre_ms) * 0.0005f;
            signal = syn.m_antialiasing.fast_f(signal);
            float ex = syn.m_levelingFilter.f(signal) * P.volume;
            // a pop: begun at a random moment while the over-run lasts (never with the spark on full load: pops is 0 then)
            float pop_in = 0.0f;
            if (pop_at < 0 && pop_left >= 1.0f && u01() < 4.0f / float(n)) { pop_left -= 1.0f; pop_at = 0; pop_len = 90 + int(u01() * 260.0f); pop_amp = kPopLevel * std::sqrt(pre_ms) * (0.5f + 0.8f * u01()); }
            if (pop_at >= 0) {
                const float e = std::exp(-float(pop_at) / (0.22f * float(pop_len)));
                pop_in = pop_amp * e * (pop_at < 6 ? 1.0f : noise());
                if (++pop_at >= pop_len) pop_at = -1;
                pop_tail = pop_conv.n;
            }
            if (pop_tail > 0) { ex += pop_conv.run(pop_in) * syn.m_levelingFilter.getAttenuation() * P.volume; --pop_tail; }
            {   // (the limiter's cut: kLimitDuck)
                const float c = mcut ? float(cut_steps[(std::min)(s * mcut / n, mcut - 1)]) : 0.0f;
                duck += (c - duck) * duck_a;
                ex *= 1.0f - kLimitDuck * duck;
            }
            ex = std::clamp(ex, -32767.0f, 32767.0f) * (1.0f / 32768.0f);
            ex_tmp[s] = ex;
        }
        if (pop_left > 3.0f) pop_left = 3.0f;
        cut_steps.clear();
        // the intake: the pulses (its DC taken off) and the airbox's ring, kept at kIntakeShare of the exhaust's RMS
        double e_ex = 0.0, e_in = 0.0;
        for (size_t s = 0; s < n; ++s) {
            in_dc += (in_tmp[s] - in_dc) * dc_a;
            const float p = in_tmp[s] - in_dc;
            in_tmp[s] = p + 0.6f * airbox.run(p);
            e_ex += double(ex_tmp[s]) * ex_tmp[s]; e_in += double(in_tmp[s]) * in_tmp[s];
        }
        const double a = 1.0 - std::exp(-double(n) / (kIntakeFollowS * sr));
        ms_ex += (e_ex / double(n) - ms_ex) * a; ms_in += (e_in / double(n) - ms_in) * a;
        const float g_want = kIntakeShare * float(std::sqrt(ms_ex / (std::max)(ms_in, 1.0e-30)));
        if (in_gain <= 0.0f) in_gain = g_want;
        float* out = in_tmp.data();
        const float g_step = (g_want - in_gain) / float(n);
        for (size_t s = 0; s < n; ++s) {
            in_gain += g_step;
            float v = cab.run(ex_tmp[s], in_tmp[s] * in_gain, cabin, cab_k);
            v += extra.run(starter, rpm_now, cylinders, boost) * (1.0f - 0.4f * cab.c);
            out[s] = v;
        }
        {   // the quiet end lifted (kLiftFromDb): a gain followed per frame, eased through it a sample at a time
            double e = 0.0;
            for (size_t s = 0; s < n; ++s) e += double(out[s]) * out[s];
            lift_ms += float(e / double(n) - double(lift_ms)) * (1.0f - std::exp(-float(n) / (0.3f * sr)));
            const float db = 10.0f * std::log10((std::max)(lift_ms, 1.0e-12f));
            const float want = std::pow(10.0f, (std::min)((std::max)(kLiftFromDb - db, 0.0f) * kLiftRatio, kLiftMaxDb) / 20.0f);
            const float step = (want - lift_g) / float(n);
            for (size_t s = 0; s < n; ++s) { lift_g += step; out[s] = std::clamp(out[s] * lift_g, -1.0f, 1.0f); }
        }
        if (!keep) return;
        if (dump) for (size_t s = 0; s < n; ++s) { const int16_t v = int16_t(std::lround(out[s] * 32767.0f)); std::fwrite(&v, 2, 1, dump); }
        const size_t w = wr.load(std::memory_order_relaxed);
        const size_t room = kRing - (w - rd.load(std::memory_order_acquire));
        const size_t m = (std::min)(n, room);
        for (size_t i = 0; i < m; ++i) ring[(w + i) & (kRing - 1)] = out[i];
        wr.store(w + m, std::memory_order_release);
    };

    double busy_s = 0.0, made_s = 0.0;
    bool warm = false;
    double warm_left = 0.6;             // (the first half second - the crank spun up from rest - is not heard)
    int prio_now = -1;
    const double step_s = 1.0 / double(sim->getSimulationFrequency());
    while (run.load(std::memory_order_relaxed)) {
        // (the player's own car: this thread above the others - set_priority)
        if (const int p = prio.load(std::memory_order_relaxed) ? 1 : 0; p != prio_now) {
            prio_now = p;
#ifdef _WIN32
            thread_priority(GetCurrentThread(), p != 0);
            if (old_synth && syn.m_thread) thread_priority(syn.m_thread->native_handle(), p != 0);
#endif
        }
        const size_t want_ahead = ahead.load(std::memory_order_relaxed);
        const size_t fill = wr.load(std::memory_order_relaxed) - rd.load(std::memory_order_acquire);
        if (warm && fill + 256 > want_ahead) {       // enough is made: nobody reads, or the playing has not caught up
            nap_us(1000);
            continue;
        }
        const double dt = warm ? (std::min)(double(want_ahead - fill) / double(LiveEngine::kRate), 0.012) : 0.01;
        const bool spark = want_spark.load(std::memory_order_relaxed);
        const bool limiter = want_limiter.load(std::memory_order_relaxed);
        // (no spark - cranking, switched off: the crank may go down to nothing; running: not under 300 rpm)
        const double rpm_to = std::clamp(double(want_rpm.load(std::memory_order_relaxed)), spark ? 300.0 : 0.0, red * 1.05);
        engine->setSpeedControl(std::clamp(double(want_throttle.load(std::memory_order_relaxed)), 0.0, 1.0));
        sim->startFrame(dt);
        // STEP BY STEP: the dyno's speed eased from the last frame's to this one's, the spark (a cut, the
        // limiter's bursts on its own clock), and the intake's flow read
        const int steps = (std::max)(sim->getFrameIterationCount(), 1);
        int k = 0;
        for (;;) {
            const double f = double(k + 1) / double(steps);
            double r = rpm_last + (rpm_to - rpm_last) * (std::min)(f, 1.0);
            bool fire = spark;
            if (limiter && spark) {
                const double period = kLimitCutS + kLimitFireS;
                const double ph = std::fmod(lim_t, period);
                const bool cut = ph < kLimitCutS;
                fire = !cut;
                // (through the cut the crank falls back; while it fires it climbs to the top again)
                const double drop = cut ? ph / kLimitCutS : 1.0 - (ph - kLimitCutS) / kLimitFireS;
                r *= 1.0 - kLimitDrop * drop;
                lim_t += step_s;
            } else lim_t = 0.0;
            ign->m_enabled = fire;
            sim->m_dyno.m_rotationSpeed = units::rpm(r);
            if (!sim->simulateStep()) break;
            float flow = 0.0f;
            for (int i = 0; i < engine->getIntakeCount(); ++i) flow += float(engine->getIntake(i)->m_flow);
            intake_steps.push_back(flow);
            cut_steps.push_back(spark && !fire ? 1 : 0);
            ++k;
        }
        rpm_last = rpm_to;
        sim->endFrame();
        if (old_synth) {        // (as before: a moment for the synthesiser's thread, then what it has)
            nap_us(600);
            static thread_local std::vector<int16_t> tmp(4096);
            for (;;) {
                const int got = sim->readAudioOutput(int(tmp.size()), tmp.data());
                if (got <= 0) break;
                if (warm) {
                    const size_t w = wr.load(std::memory_order_relaxed);
                    const size_t room = kRing - (w - rd.load(std::memory_order_acquire));
                    const size_t m = (std::min)(size_t(got), room);
                    for (size_t i = 0; i < m; ++i) ring[(w + i) & (kRing - 1)] = float(tmp[i]) * (1.0f / 32768.0f);
                    wr.store(w + m, std::memory_order_release);
                }
                if (got < int(tmp.size())) break;
            }
            intake_steps.clear(); cut_steps.clear();
        } else render(warm, float(rpm_to));
        rpm.store(float(engine->getRpm()), std::memory_order_relaxed);
        if (!warm) {
            warm_left -= dt;
            if (warm_left <= 0.0) { warm = true; ready.store(true, std::memory_order_release); }
            continue;
        }
        made_s += dt;
        if (made_s > 0.5) {     // (the CPU time of this thread - and of the old synthesiser's - over the sound made)
#ifdef _WIN32
            double cpu = thread_cpu_s(GetCurrentThread());
            if (old_synth && syn.m_thread) cpu += thread_cpu_s(syn.m_thread->native_handle());
#else
            const double cpu = 0.0;
#endif
            if (busy_s > 0.0) cost.store(float((cpu - busy_s) / made_s), std::memory_order_relaxed);
            busy_s = cpu; made_s = 0.0;
        }
    }
    if (dump) std::fclose(dump);
    // (the simulation's objects are left as they are: an engine lives until the game ends)
}

}  // namespace vibe

#endif
