#pragma once

#include "engine/sound_space.h"
#include "engine/sound_occlusion.h"

#include <glm/vec3.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vibe {

// Compile-time clip handles. Maps to a small array inside the engine —
// no string allocation per play call. Add new entries as the game
// grows; the count is the array size.
enum class ClipID : uint8_t {
    Shot = 0,
    Impact,
    Jump,
    Laser,      // player laser gun (assets/sounds/laser_shot.wav)
    AaBurst,    // anti-aircraft burst, the unmodified recording (assets/sounds/aa_burst.wav)
    Rain,       // rain bed, 8 s with a Hann envelope (assets/sounds/rain_bed.wav, synthesised)
    Splash,     // water splash (assets/sounds/water_splash.wav, synthesised)
    SamLaunch,  // missile launch: bang + rocket roar (assets/sounds/sam_launch.wav, synthesised)
    JetFlyby1,  // jet flybys (15 s recordings, one pass each)
    JetFlyby2,
    JetFlyby3,
    ExplClose1, ExplClose2, ExplClose3, ExplClose4, ExplClose5,   // war explosions, close-up
    ExplFar1, ExplFar2, ExplFar3, ExplFar4, ExplFar5,              // distant rumbling explosions
    Thunder1, Thunder2, Thunder3,   // thunder: close clap, distant roll, overhead crackle (assets/sounds/thunder_*.mp3, generated)
    RocketRoar, // the launch: 8 s of engine roar with a Hann envelope, overlapped like the rain (assets/sounds/rocket_roar.wav, synthesised)
    Beep,       // the count's tick (assets/sounds/beep.wav, synthesised)
    Land,       // landing after a fall (assets/sounds/land.ogg)
    Siren,      // a police siren: wail and yelp, 16 s that loop (assets/sounds/siren_police.wav, synthesised: engine/siren_synth.h)
    GlassCrack1, GlassCrack2,   // a bolt through a pane (assets/sounds/glass_crack_*.wav, synthesised: engine/glass_synth.h)
    GlassShatter,               // a pane coming down (assets/sounds/glass_shatter.wav, synthesised: engine/glass_synth.h)
    River,                      // running water, 8 s that loop (assets/sounds/river_loop.wav, synthesised: engine/river_synth.h)
    TyreSqueal,                 // tyres sliding on asphalt, 6 s that loop (assets/sounds/tyre_squeal.wav, synthesised: engine/tyre_synth.h)
    CarCrash1, CarCrash2, CarCrash3,   // a car striking something hard (assets/sounds/car_crash_*.wav, synthesised: engine/crash_synth.h)
    CarKnock1, CarKnock2,              // ... a bump (car_knock_*.wav)
    CarScrape,                         // ... dragged along something, 0.6 s under a Hann window, overlapped (car_scrape.wav)
    StepHard1, StepHard2, StepHard3,       // the player's footsteps on asphalt, paving, a floor (assets/sounds/step_*.wav, synthesised: engine/step_synth.h)
    StepSoft1, StepSoft2, StepSoft3,       // ... on grass and earth
    StepCrunch1, StepCrunch2, StepCrunch3, // ... on sand, snow, scree
    Bird1, Bird2, Bird3, Bird4, Bird5, Bird6, Bird7, Bird8, Bird9,   // birds' calls (assets/sounds/bird_*.wav, synthesised: engine/ambient_synth.h bird::make - the last is the owl)
    TyreRoll,                   // tyres rolling on a road at speed, 4 s that loop (assets/sounds/tyre_roll.wav, synthesised: engine/tyre_synth.h make_roll)
    Scream1, Scream2, Scream3,  // somebody frightened: two screams and a shout (assets/sounds/scream_*.wav, synthesised: engine/scream_synth.h) - the crowd, npc_world.cpp
    Door1, Door2, Door3, Door4, Door5,   // a door: opened, shut, a locked one tried, an automatic one sliding, a garage door rolling (assets/sounds/door_<n>.wav, synthesised: engine/door_synth.h)
    SirenAmbulance,             // an ambulance's two-tone hi-lo, 16 s that loop (assets/sounds/siren_ambulance.wav, synthesised: engine/siren_synth.h)
    // GUNSHOTS BY DISTANCE (assets/sounds/weapons/, synthesised: engine/gunfire_synth.h; chosen by engine/gun_sound.h) - in
    // gunfire_synth::files() order, one block: GunRifleClose1 + i is the i-th file
    GunRifleClose1, GunRifleClose2, GunRifleClose3, GunRifleClose4,   // 0 .. 30 m: the report and the action
    GunRifleMid1, GunRifleMid2, GunRifleMid3,                         // 30 .. 150 m: body and room
    GunFarOpen1, GunFarOpen2,                                         // 150 m +, open land: a dull thump
    GunFarHills1, GunFarHills2, GunFarHills3,                         // 150 m +, hills or buildings: a crack and rolling echoes
    GunPistolClose1, GunPistolClose2, GunPistolClose3,                // the service pistol, close ...
    GunPistolMid1, GunPistolMid2,                                     // ... and mid (far: the rifle's far layers, higher)
    BulletPass1, BulletPass2, BulletPass3, BulletPass4,               // a bullet going past: two cracks, two whizzes
    Count
};

// Thin wrapper around miniaudio's high-level engine. Hides the C-style
// pointer dance and exposes only what the game needs: load a clip once
// from disk, then trigger one-shots at world positions, or start/stop a
// 2D loop (footsteps, ambient).
//
// Lifecycle: construct AudioEngine once at engine init (after window
// creation, before draw); call set_listener every frame from the camera;
// destruct on shutdown (the dtor stops everything cleanly).
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // True if miniaudio came up successfully. False = no audio device or
    // init failure; trigger calls become silent no-ops.
    bool ok() const;

    // Update the 3D listener (camera position + forward). Call once per
    // render frame.
    void set_listener(glm::vec3 pos, glm::vec3 forward);

    // MUSIC (2026-12-10, the story scenes - vk_engine/story/story.cpp): a sound file played as it is, stereo, not
    // placed anywhere (no distance, no Doppler), streamed from disk, faded in and out. 0: not started.
    uint32_t music_start(const std::string& path, float volume, float fade_in_s);
    void     music_volume(uint32_t h, float volume, float fade_s);       // (eased to it over fade_s)
    void     music_stop(uint32_t h, float fade_s);                       // fades out, then frees itself
    float    music_time(uint32_t h) const;                               // seconds played (-1: none)
    static uint64_t played_frames();                                     // the device's frames played since the start (VIBE_AUDIO_RECORD: where in the file)

    // Pre-load a clip and bind it to an enum slot. Subsequent trigger
    // calls reference the ClipID directly (no string lookup). File
    // path is relative to CWD; falls back silently if missing.
    void load_clip(ClipID id, std::string_view path);

    // One-shot at a world position with optional pitch/volume jitter.
    // pitch_jitter and volume_jitter are ± randomised offsets (e.g.
    // 0.05 = ±5%). Returns immediately, plays for the clip's duration.
    void play_at(ClipID id, glm::vec3 pos,
                 float volume = 1.0f,
                 float pitch_jitter = 0.05f,
                 float volume_jitter = 0.05f);

    // 2D one-shot (no spatialisation). Used for player-local sounds
    // like the jump grunt where head position == listener.
    void play_local(ClipID id,
                     float volume = 1.0f,
                     float pitch_jitter = 0.05f,
                     float volume_jitter = 0.05f);

    // Tracked spatial voice: panned by position, NO distance attenuation
    // (the caller drives volume - e.g. a flyby recording already carries
    // its own approach / recede loudness) and no Doppler. `rate` scales
    // playback speed (and pitch); `start_s` seeks into the clip.
    // Returns a handle (0 = failed).
    uint32_t play_tracked(ClipID id, glm::vec3 pos, float volume,
                          float rate, float start_s);
    // Fire-and-forget spatial effect: panned, no distance attenuation
    // (caller sets volume), starts after `delay_s` (speed of sound) and
    // runs through its own low-pass at `lpf_hz` (air absorption; <= 0 or
    // >= 18 kHz = no filter).
    void     play_effect(ClipID id, glm::vec3 pos, float volume, float pitch,
                         float delay_s, float lpf_hz, int lpf_order = 2, float start_s = 0.0f);
    size_t   active_effects() const;          // scheduled + playing play_effect voices
    void     set_voice(uint32_t h, glm::vec3 pos, float volume);
    // A tracked voice goes through what is between like every placed sound (sound_occlusion.h);
    // its caller may add a tone of its own on top (the rain under a roof): loudness x gain, low-pass.
    void     set_voice_tone(uint32_t h, float gain, float lowpass_hz);
    void     set_voice_rate(uint32_t h, float rate);
    float    voice_time(uint32_t h) const;   // playback position in the clip (s)
    void     stop_voice(uint32_t h, float fade_s);
    bool     voice_playing(uint32_t h) const;

    // ENGINES (a car's sound). A set is a list of loops recorded at steady engine speeds, each
    // twice: under load and coasting (assets/sounds/engines/<name>.txt: `rpm on.wav off.wav`
    // a line - rendered from an engine simulation by C:/Users/.../engine-sim/vibe, see
    // docs/ARCHITECTURE.md "Car sound"). A voice plays the two loops either side of the
    // engine's speed, each pitched to it, cross-faded by speed and by load, through its own
    // spatialiser (below): the caller gives where it is, how fast it moves and how loud it is
    // at its source; distance, tone, Doppler, direction, what is in the way and the echo of
    // the surroundings are the spatialiser's.
    //   level: the engine's loudness beside it (its load and speed, the kind of car).
    //   ridden_hz > 0: the listener rides in or with this car - no distance law, no Doppler,
    //     in the middle, through this low-pass (the cabin's, the chase view's).
    //   simple: one loop only (a car far off).
    // Returns what is heard of it now (Heard::gain is what to judge a voice's worth by: a
    // voice may be let go once it is 0).
    int      engine_set_load(std::string_view list_file);        // -1: not there
    uint32_t engine_start(int set, sound_space::Shape shape = {});   // 0: failed
    struct Heard;
    Heard    engine_update(uint32_t h, glm::vec3 pos, glm::vec3 vel, float rpm, float load, float level, float ridden_hz = 0.0f, bool simple = false);
    void     engine_stop(uint32_t h);

    // SOUND IN SPACE: the spatialiser every moving source goes through (the curves:
    // sound_space.h; the filters, the ears and the reverb: sound_dsp.h; docs/ARCHITECTURE.md
    // "Sound in space"). Per source, from where it is and where the listener is: loudness by
    // the distance down to silence, the air's low-pass, Doppler, equal-power panning with the
    // far ear later and duller, a hill or a building in the way, and its share of the one
    // reverb. Everything is followed over time - a source comes out of silence and goes back
    // into it; nothing steps.
    struct Heard {
        float gain = 0.0f;          // the loudness it has now (source level x distance x what is in the way), followed; 0 = silent
        float distance = 0.0f;      // m
        float cutoff_hz = 0.0f;     // its low-pass
        float doppler = 1.0f;       // the pitch ratio
        float pan = 0.0f;           // -1 left .. +1 right
        float send = 0.0f;          // what goes to the reverb
        float occlusion = 0.0f;     // 0 clear .. 1 behind a hill or a building (none of the highs come through)
        uint16_t between = 0;       // what is between (sound_occl::kLand, kWall, ... bits)
        float out_rms = 0.0f;       // what its voice puts into each ear now (RMS, measured on the audio thread: the mix's real share)
    };
    // A SOURCE: any clip, looping or not, at a place in the world (a siren, a generator, a
    // radio). The whole interface:
    //     h = source_start(ClipID::X, { ref_m, top_hz });       // once (0: failed)
    //     source_update(h, pos, vel, level, pitch);             // every frame it sounds
    //     source_stop(h);                                       // fades to nothing, then frees itself
    // level 1 = the clip as recorded, heard from within Shape::ref_m; a level of 0 fades it
    // out without letting it go. Not updated for a frame: it keeps its last place.
    // Shape also says how far it carries (hear_m: an engine 450 m, sound_space::kSirenShape
    // 1 km). start_s: where in the clip it begins.
    uint32_t source_start(ClipID id, sound_space::Shape shape = {}, bool loop = true, float start_s = 0.0f);
    Heard    source_update(uint32_t h, glm::vec3 pos, glm::vec3 vel, float level = 1.0f, float pitch = 1.0f);
    void     source_stop(uint32_t h);
    // A STREAM: a source whose samples are made while it plays (a live engine: live_engine.h).
    // `read` is called ON THE AUDIO THREAD for mono floats at `rate`: no lock, no allocation
    // in it. Placed as an engine is (ridden_hz as there). stream_stop: when it returns `read`
    // is not called again.
    using StreamRead = size_t (*)(void* user, float* out, size_t frames);
    uint32_t stream_start(StreamRead read, void* user, int rate, sound_space::Shape shape = {});
    Heard    stream_update(uint32_t h, glm::vec3 pos, glm::vec3 vel, float level, float ridden_hz = 0.0f);
    void     stream_stop(uint32_t h);
    // What a clip is called (its file's name) and how long it is; where the listener is; what
    // is between the listener and a place (the occlusion probe's answer, 0 clear .. 1 blocked).
    std::string clip_name(ClipID id) const;
    float    clip_seconds(ClipID id) const;
    // A clip's samples, decoded again from its file as mono floats at `rate` (game thread, slow: for
    // building something from a recording once - jet_far.h's roar loop). Empty when it is not there.
    std::vector<float> clip_pcm(ClipID id, int rate) const;
    // A sound file's samples as they are in it (wav, flac, mp3, ogg): its own rate and channels, 16 bit, interleaved.
    // Any thread (it touches nothing of the engine); slow - for a worker. False: not there or not a sound file.
    static bool decode_file(const char* path, int& rate, int& channels, std::vector<int16_t>& pcm);
    glm::vec3 ear() const;
    float    blocked(glm::vec3 source) const;
    sound_occl::Result occlusion_at(glm::vec3 source) const;      // ... all of it: the gain and the low-pass it gives
    bool     voice_heard(uint32_t h, Heard& out) const;      // a tracked voice as its node has it (false: none)
    // The surroundings (how much echo, the listener under a roof or in a cabin): from the game
    // a few times a second, followed smoothly.
    void     set_space(const sound_space::Space& s);
    sound_space::Space space() const;       // as it is now (followed)
    // What is between the listener's ear and a source (engine/sound_occlusion.h: the gain and the
    // low-pass it gives). Asked on the game thread for each source, the near and loud ones every
    // 0.1 s, the far and faint every 0.5 s, at most kOccPerFrame a frame (audio.cpp); followed smoothly.
    using OcclusionProbe = std::function<sound_occl::Result(glm::vec3 ear, glm::vec3 source)>;
    void     set_occlusion_probe(OcclusionProbe fn);
    void     set_listener_velocity(glm::vec3 v);
    void     engine_counts(int& voices, int& loops_playing) const;       // engine voices held, and how many of their loops are being mixed

    // What the mixer costs: the time the audio thread spent filling the device's buffer since the
    // last call, and how much sound that was (ms / ms = the share of one core). Two clock reads a
    // block (about every 10 ms); everything the engine plays is in it, not only the cars.
    struct MixerCost { double mix_ms = 0.0, audio_ms = 0.0; uint64_t blocks = 0; };
    MixerCost mixer_cost_take();

    // Master volume (0..1). Persisted via settings.cpp.
    void set_master_volume(float v);
    // LOUDNESS MASKING: the whole mix x g (0.05..1) while something very loud is heard (a jet
    // overhead - jet_roar.h duck_db); that loud sound's caller gives its own level x 1/g so it alone
    // keeps its loudness. The output's peak limiter (audio.cpp, -1 dBFS) is the last guard:
    // limiter_take() = the lowest gain it used since the last call (1 = it did nothing).
    void  set_duck(float g);
    float duck() const;
    float limiter_take();

    // Freeze / resume every voice (pause menu). Scheduled starts keep their
    // remaining delay because the engine clock stops with the device.
    void set_paused(bool paused);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibe
