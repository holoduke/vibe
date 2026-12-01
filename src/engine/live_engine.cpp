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
void LiveEngine::set_priority(bool) {}
size_t LiveEngine::read(float*, size_t) { return 0; }
float LiveEngine::cost() const { return 0.0f; }
float LiveEngine::rpm() const { return 0.0f; }
unsigned LiveEngine::underruns() const { return 0; }
const std::string& LiveEngine::info() const { static const std::string s; return s; }
}  // namespace vibe

#else

#include "scripting/include/compiler.h"
#include "include/simulator.h"
#include "include/engine.h"
#include "include/vehicle.h"
#include "include/transmission.h"
#include "include/exhaust_system.h"
#include "include/impulse_response.h"
#include "include/ignition_module.h"
#include "include/units.h"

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

// A thread's priority (Windows; elsewhere nothing): the player's own engine above the game's
// workers, so that a busy frame takes the time from them and not from what is heard.
void thread_priority(void* native, bool high) {
#ifdef _WIN32
    if (native) SetThreadPriority(static_cast<HANDLE>(native), high ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_NORMAL);
#else
    (void)native; (void)high;
#endif
}

}  // namespace

struct LiveEngine::Impl {
    std::string script, info;
    std::thread thread;
    std::atomic<bool> run{ true }, ready{ false }, failed{ false };
    std::atomic<float> want_rpm{ 800.0f }, want_throttle{ 0.0f };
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

void LiveEngine::drive(float rpm, float throttle) {
    impl_->want_rpm.store(rpm, std::memory_order_relaxed);
    impl_->want_throttle.store(throttle, std::memory_order_relaxed);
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
    sim->setTargetSynthesizerLatency(0.05);
    Synthesizer::AudioParameters ap = sim->synthesizer().getAudioParameters();
    ap.inputSampleNoise = float(engine->getInitialJitter());
    ap.airNoise = float(engine->getInitialNoise());
    ap.dF_F_mix = float(engine->getInitialHighFrequencyGain());
    ap.levelerTarget = 13000.0f;        // (as the loops are baked: headroom; the game sets the loudness)
    sim->synthesizer().setAudioParameters(ap);
    for (int i = 0; i < engine->getExhaustSystemCount(); ++i) {
        ImpulseResponse* r = engine->getExhaustSystem(i)->getImpulseResponse();
        std::vector<int16_t> ir;
        if (!read_wav16(r->getFilename(), ir)) { info = "impulse response " + r->getFilename() + " is not a 16 bit wav"; failed = true; return; }
        sim->synthesizer().initializeImpulseResponse(ir.data(), unsigned(ir.size()), float(r->getVolume()), i);
    }
    sim->startAudioRenderingThread();
    {
        char b[160];
        std::snprintf(b, sizeof(b), "%d cylinders, %.1f l, red line %.0f rpm, simulated at %d Hz", engine->getCylinderCount(),
                      engine->getDisplacement() / units::L, units::toRpm(engine->getRedline()), sim->getSimulationFrequency());
        info = b;
    }
    // The crank is held at the game's speed by the dynamometer, both ways: it turns the engine
    // over from standstill (no starter) and holds it back under throttle.
    engine->getIgnitionModule()->m_enabled = true;
    sim->m_starterMotor.m_enabled = false;
    sim->m_dyno.m_enabled = true;
    sim->m_dyno.m_hold = true;
    const double red = units::toRpm(engine->getRedline());

    std::vector<int16_t> tmp(4096);
    // VIBE_LIVE_DUMP=<dir>: what this engine makes, as 16 bit mono 44.1 kHz samples without a header, to <dir>/<script's name>.<n>.raw (to measure it)
    std::FILE* dump = nullptr;
    if (const char* d = std::getenv("VIBE_LIVE_DUMP")) {
        static std::atomic<int> nth{ 0 };
        const size_t a = script.find_last_of("/\\") + 1;
        dump = std::fopen((std::string(d) + "/" + script.substr(a) + "." + std::to_string(nth.fetch_add(1)) + ".raw").c_str(), "wb");
    }
    double busy_s = 0.0, made_s = 0.0;
    bool warm = false;
    auto pull = [&](bool keep) {        // what the synthesiser has made, into the ring
        for (;;) {
            const int n = sim->readAudioOutput(int(tmp.size()), tmp.data());
            if (n <= 0) break;
            if (keep) {
                if (dump) std::fwrite(tmp.data(), 2, size_t(n), dump);
                const size_t w = wr.load(std::memory_order_relaxed);
                const size_t room = kRing - (w - rd.load(std::memory_order_acquire));
                const size_t m = (std::min)(size_t(n), room);
                for (size_t i = 0; i < m; ++i) ring[(w + i) & (kRing - 1)] = float(tmp[i]) * (1.0f / 32768.0f);
                wr.store(w + m, std::memory_order_release);
            }
            if (n < int(tmp.size())) break;
        }
    };
    double warm_left = 0.6;             // (the first half second - the crank spun up from rest - is not heard)
    int prio_now = -1;
    while (run.load(std::memory_order_relaxed)) {
        // (the player's own car: this thread and the synthesiser's above the others - set_priority)
        if (const int p = prio.load(std::memory_order_relaxed) ? 1 : 0; p != prio_now) {
            prio_now = p;
#ifdef _WIN32
            thread_priority(GetCurrentThread(), p != 0);
            if (sim->synthesizer().m_thread) thread_priority(sim->synthesizer().m_thread->native_handle(), p != 0);
#endif
        }
        const size_t want_ahead = ahead.load(std::memory_order_relaxed);
        const size_t fill = wr.load(std::memory_order_relaxed) - rd.load(std::memory_order_acquire);
        if (warm && fill + 256 > want_ahead) {       // enough is made: nobody reads, or the playing has not caught up
            nap_us(1000);
            continue;
        }
        const double dt = warm ? (std::min)(double(want_ahead - fill) / double(LiveEngine::kRate), 0.012) : 0.01;
        sim->m_dyno.m_rotationSpeed = units::rpm(std::clamp(double(want_rpm.load(std::memory_order_relaxed)), 300.0, red * 1.05));
        engine->setSpeedControl(std::clamp(double(want_throttle.load(std::memory_order_relaxed)), 0.0, 1.0));
        const auto t0 = std::chrono::steady_clock::now();
        sim->startFrame(dt);
        while (sim->simulateStep()) {}
        sim->endFrame();
        const auto t1 = std::chrono::steady_clock::now();
        // (the synthesiser renders on its own thread: a moment for it, then take what it has)
        nap_us(600);
        pull(warm);
        rpm.store(float(engine->getRpm()), std::memory_order_relaxed);
        if (!warm) {
            warm_left -= dt;
            if (warm_left <= 0.0) { warm = true; ready.store(true, std::memory_order_release); }
            continue;
        }
        busy_s += std::chrono::duration<double>(t1 - t0).count(); made_s += dt;
        if (made_s > 0.5) { cost.store(float(busy_s / made_s), std::memory_order_relaxed); busy_s = 0.0; made_s = 0.0; }
    }
    if (dump) std::fclose(dump);
    sim->endAudioRenderingThread();
    // (the simulation's objects are left as they are: an engine lives until the game ends)
}

}  // namespace vibe

#endif
