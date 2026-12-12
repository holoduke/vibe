#pragma once
// WORLD SOUND (2026-11-30): every sound that has a place in the world, in one list.
//
// The game starts, moves and stops its sounds here - an engine, a siren, the river, a shot, an
// explosion, the rain - and for each one that is active the list holds what it is and how the
// listener has it now:
//
//     where it is and how fast it moves, how loud it is at its source,
//     its DISTANCE, its DIRECTION (bearing and elevation from where the listener looks, and the
//     side it is heard on), how much is BETWEEN it and the listener (a hill, a building: 0 clear
//     .. 1 blocked), and what comes of those: the loudness heard, the low-pass, the Doppler
//     shift, its share of the surroundings' echo.
//
// active() is that list (a HUD, a debugger, AI that hears can read it); VIBE_LOG_WORLD_SOUND=<s>
// writes it to the log every s seconds (default 2).
//
// It is the front door, not a second mixer. The sound itself is AudioEngine's (audio.h: the
// spatialiser, the loops, the clips) and the curves are sound_space.h's; this class owns the
// handles, keeps the list, and makes a LIVE ENGINE (live_engine.h: simulated on its own thread
// while it sounds) for an engine that asks for one, cross-faded with that engine's loops.
//
// Calls keep AudioEngine's names and arguments, so a call site reads the same. Game thread only.
// Sounds without a place (the player's own click, jump, landing) stay AudioEngine::play_local.
#include "engine/audio.h"
#include "engine/live_engine.h"

#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vibe {


class WorldSound {
public:
    enum class Kind : uint8_t {
        Engine,         // an engine: loops, or simulated live (Sound::live)
        Source,         // a clip through the spatialiser, looping (a siren, the river) or once (a shot)
        Voice,          // a tracked voice the game steers itself (a jet's fly-by, the rain, the rocket)
        Shot,           // fire and forget (an impact, a splash, an explosion with its delay)
    };
    struct Sound {
        uint32_t    id = 0;
        Kind        kind = Kind::Shot;
        std::string name;
        // at its source
        glm::vec3   pos{0.0f}, vel{0.0f};
        float       level = 0.0f;           // how loud it is beside it
        // as the listener has it
        float       distance = 0.0f;        // m
        float       bearing_deg = 0.0f;     // 0 ahead, +90 to the right, +-180 behind
        float       elevation_deg = 0.0f;   // + above
        float       pan = 0.0f;             // -1 left .. +1 right
        float       blocked = 0.0f;         // what is between: 0 clear .. 1 behind a hill or a building
        uint16_t    between = 0;            // ... what it is (sound_occl::kLand, kWall, kTrees, kInCabin ... bits)
        float       gain = 0.0f;            // the loudness heard
        float       lowpass_hz = 0.0f;      // its tone (0: not filtered)
        float       doppler = 1.0f;         // pitch ratio
        float       reverb = 0.0f;          // its share of the surroundings' echo
        float       out_rms = 0.0f;         // what its voice puts into each ear now (RMS, measured on the audio thread)
        bool        ridden = false;        // the listener rides in or with it: no distance law
        bool        live = false;           // an engine simulated as it sounds
        float       rpm = 0.0f, load = 0.0f;// an engine's
        float       age_s = 0.0f;           // how long it has sounded
        float       left_s = -1.0f;         // how long it still will (-1: until it is stopped)
    };

    explicit WorldSound(AudioEngine& audio);
    ~WorldSound();
    WorldSound(const WorldSound&) = delete;
    WorldSound& operator=(const WorldSound&) = delete;

    // Once a frame, before the frame's sounds: where the listener is and looks.
    void set_listener(glm::vec3 pos, glm::vec3 forward);
    const std::vector<Sound>& active() const { return list_; }
    const Sound* find(uint32_t id) const;

    // ENGINES (audio.h "ENGINES"). live: simulate it instead of playing its loops (the car the
    // player drives) - where the simulator is not built in, or until its script has compiled,
    // the loops play.
    int      engine_set_load(std::string_view list_file);        // (a kind of engine is loaded once, however many cars have it)
    // The player's own vehicle is ALWAYS live. So that its engine runs the moment the player
    // takes the wheel, the game warms the engines of the cars near the player: the script is
    // compiled and the engine turned over on its thread, which then rests until it is heard.
    void     engine_prewarm(int set);
    // (2026-12-12) whether an engine of this kind can sound live now: one is made and has run in (or none ever will be -
    // not built in, switched off, its script failed). The driven car's start waits for it, or the starter is missed.
    bool     live_ready(int set) const;
    uint32_t engine_start(int set, sound_space::Shape shape = {}, std::string name = {});
    // live: this engine asks to be simulated. The one the listener rides (ridden_hz > 0) always
    // is; of the others as many as max_live_ leaves (each costs about half a core) - who asks is
    // the game's choice (the nearest). An engine that is not given one plays its loops.
    // own: the player's own car (2026-12-12) - always live, and told all of LiveEngine::Control (car_voice.h:
    // the start, the stop, the shifts, the limiter, the pops, the cabin); also when the listener does not
    // ride it (the run-down after getting out). Its rpm and load are then own->rpm / own->throttle.
    AudioEngine::Heard engine_update(uint32_t id, glm::vec3 pos, glm::vec3 vel, float rpm, float load, float level,
                                     float ridden_hz = 0.0f, bool simple = false, bool live = false, const LiveEngine::Control* own = nullptr);
    void     engine_stop(uint32_t id);

    // A SYNTHESISED engine (audio.h "A STREAM"): its samples are made as it sounds, by `read`
    // on the audio thread (a jet: jet_synth.h). Listed as an engine that is live.
    uint32_t stream_start(std::string name, AudioEngine::StreamRead read, void* user, int rate, sound_space::Shape shape = {});
    AudioEngine::Heard stream_update(uint32_t id, glm::vec3 pos, glm::vec3 vel, float level, float ridden_hz = 0.0f);
    void     stream_stop(uint32_t id);        // (when it returns `read` is not called again)

    // SOURCES (audio.h "A SOURCE").
    uint32_t source_start(ClipID clip, sound_space::Shape shape = {}, bool loop = true, float start_s = 0.0f);
    AudioEngine::Heard source_update(uint32_t id, glm::vec3 pos, glm::vec3 vel, float level = 1.0f, float pitch = 1.0f);
    void     source_stop(uint32_t id);

    // VOICES the game steers itself.
    uint32_t play_tracked(ClipID clip, glm::vec3 pos, float volume, float rate, float start_s);
    void     set_voice(uint32_t id, glm::vec3 pos, float volume);
    void     set_voice_tone(uint32_t id, float gain, float lowpass_hz);      // (audio.h: the caller's own filter on top of what is between)
    void     set_voice_rate(uint32_t id, float rate);
    float    voice_time(uint32_t id) const;
    void     stop_voice(uint32_t id, float fade_s);
    bool     voice_playing(uint32_t id) const;

    // SHOTS.
    void     play_at(ClipID clip, glm::vec3 pos, float volume = 1.0f, float pitch_jitter = 0.05f, float volume_jitter = 0.05f);
    // obstacles: a hill or a building between it and the listener makes it quieter and duller
    // (false: the caller has looked at that itself).
    void     play_effect(ClipID clip, glm::vec3 pos, float volume, float pitch, float delay_s, float lpf_hz, int lpf_order = 2, float start_s = 0.0f, bool obstacles = true);

    // The live engines: how many are made, and what the one that sounds costs (a core's share).
    struct LiveCost { int engines = 0, sounding = 0; float core_share = 0.0f; unsigned underruns = 0; };
    LiveCost live_cost() const;

private:
    struct Entry;
    struct Live;
    Entry*   entry(uint32_t id);
    const Entry* entry(uint32_t id) const;
    Entry&   add(Kind kind, std::string name);
    Live*    live_for(int set, uint32_t id, bool make, bool own);
    void     live_release(uint32_t id);
    void     live_budget();                             // (twice a second: gaps and cost -> how many others may be live)
    void     place(Entry& e, glm::vec3 pos, glm::vec3 vel, float level);
    void     heard(Entry& e, const AudioEngine::Heard& h);
    void     drop(uint32_t id);

    AudioEngine& audio_;
    std::vector<std::unique_ptr<Entry>> entries_;
    std::vector<Sound> list_;
    std::vector<std::string> set_names_;                // an engine set's name (its list file's)
    std::vector<std::unique_ptr<Live>> live_;           // the live engines made so far: each of one kind, had by one sound or resting
    int      max_live_ = 4;                             // how many may sound at once (VIBE_LIVE_ENGINES): the player's own and the nearest others
    // THE BUDGET (live_budget): the player's own engine first. When it misses samples, or the live
    // engines together cost more than budget_cores_ (VIBE_LIVE_BUDGET, cores), one other car fewer
    // may be live (it goes back to its loops, cross-faded); an other car that misses samples
    // itself goes back too. After 8 s without a gap one more is let in again, up to max_live_ - 1.
    int      others_allowed_ = 3;
    float    budget_cores_ = 2.0f, budget_wait_ = 0.5f, calm_s_ = 0.0f;
    glm::vec3 ear_{0.0f}, front_{0.0f, 0.0f, -1.0f}, right_{1.0f, 0.0f, 0.0f};
    float    dt_ = 0.016f, log_wait_ = 0.0f, log_every_ = 0.0f;
    uint32_t next_id_ = 1;
    bool     no_live_ = false;
};

}  // namespace vibe
