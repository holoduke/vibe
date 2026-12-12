#pragma once
// A LIVE ENGINE: an engine simulated while it is heard (2026-11-30), instead of loops recorded
// from the same simulation at fixed speeds (audio.h "ENGINES"). The simulation - crank, valves,
// gas in the cylinders and the exhaust, every combustion - is the one the loops are baked with
// (an open-source engine simulator, MIT; built without its application). It runs ON A THREAD OF
// ITS OWN: the game thread only says how fast the engine turns and how far the throttle is open
// (and, for the player's own car, the rest of `Control`), the audio thread only takes samples out
// of a ring.
//
//   game thread     drive(rpm, throttle) / control(c)   atomics
//   engine thread   simulates as much time as the ring has room for (so the sound is made at
//                   exactly the pace it is played, Doppler shift and all), about every 2 ms, and
//                   turns what the simulation gives into sound itself (below)
//   audio thread    read(out, frames)                   lock-free; silence if the ring is empty
//
// The engine's speed is the game's (the car's own physics): the simulated crank is held at it
// by the simulator's dynamometer, and the throttle decides what burns. So the note always fits
// the car, and what changes with the throttle - the bark under load, the burble and the pops
// on the over-run, each cylinder's pulse - is simulated, not cross-faded.
//
// THE SOUND IS MADE ON THE ENGINE'S THREAD (2026-12-12). The simulator's own synthesiser ran on a
// thread of its own with the exhaust's impulse response as a plain convolution - up to 10000 taps a
// sample, once per exhaust system: two systems x 10000 taps x 44100 a second is 0.9 billion
// multiply-adds a second for the estate's (and every other two-pipe engine with the long "reverb"
// response), more than that thread kept up with beside the others - the estate's gaps
// (`underruns`), the cause not known until now. Its cost was not in cost() either (that measured the
// simulation only). Now the same chain is run here, sample for sample (the jitter, the DC filter,
// the derivative mix, the air noise, the anti-aliasing, the leveller), with the convolution done
// as one vectorised dot product per sample (AVX2 + FMA, the game's baseline), and exhaust systems
// with the same response summed before it (a convolution is linear: the same sum, half the work).
// cost() is now everything this engine costs. Besides the exhaust it gives the INTAKE (the air
// drawn in, read from the simulation every step) for the cabin (car_voice.h CabinShaper).
//
// Costs a good part of one core while it sounds (cost() says how much) and nothing when nobody
// reads it.
//
// Built only where the simulator is found (CMake: VIBE_ENGINE_SIM_DIR; VIBE_LIVE_ENGINE is
// defined then). Without it available() is false and create() gives nothing: the loops play.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace vibe {

class LiveEngine {
public:
    static constexpr int kRate = 44100;         // what read() gives: mono floats at this rate

    // What the player's own car's engine is told (car_voice.h OwnEngine::step makes it; another car's
    // engine gets only rpm and throttle - drive()).
    struct Control {
        float rpm = 800.0f, throttle = 0.0f;
        bool  spark = true;         // false: the ignition off (cranking, a cut in a change of gear, switched off)
        bool  limiter = false;      // at the rev limiter: the spark cut in bursts, the crank falling back a little each time
        float starter = 0.0f;       // the starter motor's whine 0..1
        float pops = 0.0f;          // over-run: how likely an afterfire pop is now 0..1
        float boost = 0.0f;         // a turbo's boost 0..1 (its whistle)
        uint32_t blowoff = 0;       // counted up for each blow-off
        float cabin = 0.0f;         // 0 heard from outside (the exhaust forward) .. 1 from the driver's seat (car_voice.h CabinShaper)
    };

    static bool available();
    // script: the engine (assets/engine_sim/<kind>.mr). Returns at once: the script is compiled
    // on the engine's thread (ready() says when it runs; failed() that it never will).
    static std::unique_ptr<LiveEngine> create(const std::string& script);
    ~LiveEngine();

    bool  ready() const;
    bool  failed() const;
    void  drive(float rpm, float throttle);     // game thread, every frame it sounds (the rest of Control as by default)
    void  control(const Control& c);            // game thread: all of it (the player's own car)
    // The player's own car: its thread above the others and the game's workers, and 100 ms made
    // ahead instead of 50 (it never starves; world_sound.cpp's budget takes live engines from the
    // other cars first).
    void  set_priority(bool own);
    // A stream begins to read it: what was made ahead while nobody listened is dropped but for a
    // short bit (a start is heard at once, not after 100 ms of the old idle). Game thread, before
    // the stream is started.
    void  fresh();
    size_t read(float* out, size_t frames);     // audio thread
    // What it costs: the share of one core its simulation AND its sound take while it sounds, the
    // speed the simulated crank turns at, and how often the audio thread found the ring empty.
    float cost() const;
    float rpm() const;
    unsigned underruns() const;
    const std::string& info() const;            // "4 cylinders, 2.5 l, simulated at 10000 Hz"

private:
    LiveEngine();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vibe
