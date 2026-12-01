#pragma once
// A LIVE ENGINE: an engine simulated while it is heard (2026-11-30), instead of loops recorded
// from the same simulation at fixed speeds (audio.h "ENGINES"). The simulation - crank, valves,
// gas in the cylinders and the exhaust, every combustion - is the one the loops are baked with
// (an open-source engine simulator, MIT; built without its application). It runs ON A THREAD OF
// ITS OWN, and its synthesiser on another: the game thread only says how fast the engine turns
// and how far the throttle is open, the audio thread only takes samples out of a ring.
//
//   game thread     drive(rpm, throttle)            two atomics
//   engine thread   simulates as much time as the ring has room for (so the sound is made at
//                   exactly the pace it is played, Doppler shift and all), about every 2 ms
//   audio thread    read(out, frames)               lock-free; silence if the ring is empty
//
// The engine's speed is the game's (the car's own physics): the simulated crank is held at it
// by the simulator's dynamometer, and the throttle decides what burns. So the note always fits
// the car, and what changes with the throttle - the bark under load, the burble and the pops
// on the over-run, each cylinder's pulse - is simulated, not cross-faded.
//
// Costs a good part of one core while it sounds (cost() says how much) and nothing when nobody
// reads it: for the car the player drives, not for the traffic.
//
// Built only where the simulator is found (CMake: VIBE_ENGINE_SIM_DIR; VIBE_LIVE_ENGINE is
// defined then). Without it available() is false and create() gives nothing: the loops play.
#include <cstddef>
#include <memory>
#include <string>

namespace vibe {

class LiveEngine {
public:
    static constexpr int kRate = 44100;         // what read() gives: mono floats at this rate

    static bool available();
    // script: the engine (assets/engine_sim/<kind>.mr). Returns at once: the script is compiled
    // on the engine's thread (ready() says when it runs; failed() that it never will).
    static std::unique_ptr<LiveEngine> create(const std::string& script);
    ~LiveEngine();

    bool  ready() const;
    bool  failed() const;
    void  drive(float rpm, float throttle);     // game thread, every frame it sounds
    // The player's own car: its thread and its synthesiser's above the others' and the game's
    // workers, and 100 ms made ahead instead of 50 (it never starves; world_sound.cpp's budget
    // takes live engines from the other cars first).
    void  set_priority(bool own);
    size_t read(float* out, size_t frames);     // audio thread
    // What it costs: the share of one core its simulation takes while it sounds, the speed the
    // simulated crank turns at, and how often the audio thread found the ring empty.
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
