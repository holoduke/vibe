// THE BEACH BAR'S MUSIC (2026-12-06; third pass the same day: THE EVENING'S PROGRAMME - engine/beach_party.h
// has the rules, tests/test_beach.cpp [beach] holds them).
//
// What plays: the track of the hour (beachparty::slot_at over the clock the beach's people keep): by day the
// lounge track (relaxed electronic jazz house, quiet, and quieter away from the bar); from a quarter to seven the
// DJ's set - sunset, tropical, funk, house - loud; the last hour slow; nothing once the bar is closed. In the rain the stage is not played from: the lounge track stays.
// The tracks are tools/music/make_party_music.py's (every note synthesised; assets/music/beach_party.txt names
// them, their tempo and their loop in samples) - stereo OGG files, decoded on a worker when they are needed
// (this track, and the next one a minute before its hour) and let go again. The day's track (2026-12-10) is a
// generated lounge track made a seamless stereo OGG loop by tools/music/bar_day_track.py; the old mono WAV of the
// second pass is the fallback when the index is missing.
//
// How it is heard: TWO streams of the spatialiser, one from each of the stage's speakers (the file's left
// channel from the east one, its right from the west one) - loudness by distance (full on the dance floor,
// there on the sand, a murmur on the bluff, gone before the town), the air's low-pass, and what stands
// between (behind the bar's building it is duller: sound_occlusion.h). A change of track is the DJ's:
// the outgoing one sinks under a low-pass that closes while the next comes up (beachparty::Deck, 6 s).
//
// THE SAME FOR EVERYBODY: which track is the game clock's (the host's, on a LAN); where in its loop is the
// session's clock modulo the loop's length (a game alone: its own clock). Nothing is sent. The beat the
// lights and the dancers follow comes from the same number (beach_party_now()).
//
// Hooks: VIBE_NO_BEACH_MUSIC=1 (silent; the beat still runs), VIBE_LOG_BEACH=1 (reads, changes of track).
#include "engine/audio.h"
#include "engine/beach_party.h"
#include "engine/jobs.h"
#include "engine/log.h"
#include "engine/station_music.h"
#include "engine/vk_engine/state/beach_party.h"
#include "engine/world_sound.h"
#include "npc/beach_day.h"

#include <glm/glm.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <vector>

namespace vibe {
namespace {
namespace bp = beachparty;
namespace sm = station_music;
// heard: full within 7 m of a speaker (the dance floor), bright; on the sand 30 m off -13 dB; on the bluff's
// top (90 m and a cliff's edge) a murmur; from 170 m it fades to nothing at 260 m - before the town's middle
constexpr sound_space::Shape kShape{ 7.0f, 12000.0f, 260.0f, 0.05f, sound_space::kAirHalfM };
constexpr float kLevel = 0.9f;
constexpr float kIn = 320.0f, kOut = 380.0f;
constexpr int   kOutRate = 32000;                   // what the two streams give (a 24 kHz track is stepped through at 3/4)
constexpr float kSpeakerHalf = 2.25f;               // the speakers stand this far either side of the `sound` place (make_beach.py: x 4.4 and 8.9)

struct Loaded {
    bp::Track t;
    std::vector<int16_t> pcm;      // the loop only, interleaved; one frame more at the end (= the first) for the step between
    uint64_t frames = 0;
};
// What the audio thread reads: two tracks, their gains, the outgoing one's low-pass, a place to be at.
struct Mix {
    std::atomic<const Loaded*> a{ nullptr }, b{ nullptr };
    std::atomic<float> ga{ 0.0f }, gb{ 0.0f }, lp_a{ 0.0f };
    std::atomic<uint32_t> gen{ 0 };
    std::atomic<uint32_t> seek_seq{ 0 };
    std::atomic<double> seek_a{ 0.0 }, seek_b{ 0.0 };       // frames into each loop
};
struct Reader {
    Mix* mix = nullptr; int ch = 0;
    double pa = 0.0, pb = 0.0; float ga = 0.0f, gb = 0.0f, z1 = 0.0f, z2 = 0.0f, lp = 0.0f;
    uint32_t seen_seek = 0;
    const Loaded* la = nullptr; const Loaded* lb = nullptr;
    std::atomic<uint32_t> ack{ 0 };
    std::atomic<double> at_a{ 0.0 };                        // where it is in a's loop (frames): the game thread's check against the clock
    static float tap(const Loaded* L, double& p, int ch) {
        if (!L || L->frames == 0) return 0.0f;
        const double step = double(L->t.rate) / double(kOutRate);
        const uint64_t i = uint64_t(p); const float f = float(p - double(i));
        const int c = L->t.channels, k = ch < c ? ch : 0;
        const float s0 = float(L->pcm[size_t(i) * size_t(c) + size_t(k)]), s1 = float(L->pcm[size_t(i + 1) * size_t(c) + size_t(k)]);
        p += step; if (p >= double(L->frames)) p -= double(L->frames);
        return (s0 + (s1 - s0) * f) * (1.0f / 32768.0f);
    }
    // AUDIO THREAD
    size_t read(float* out, size_t n) {
        const uint32_t g = mix->gen.load(std::memory_order_acquire);
        const Loaded* A = mix->a.load(std::memory_order_acquire); const Loaded* B = mix->b.load(std::memory_order_acquire);
        if (A != la) { if (A && A == lb) { pa = pb; } la = A; z1 = z2 = 0.0f; }      // (the incoming track became the playing one: on from where it is)
        if (B != lb) lb = B;
        const uint32_t sk = mix->seek_seq.load(std::memory_order_acquire);
        if (sk != seen_seek) {
            seen_seek = sk;
            pa = mix->seek_a.load(std::memory_order_relaxed); pb = mix->seek_b.load(std::memory_order_relaxed);
        }
        if (A && pa >= double(A->frames)) pa = 0.0;
        if (B && pb >= double(B->frames)) pb = 0.0;
        const float ta = mix->ga.load(std::memory_order_relaxed), tb = mix->gb.load(std::memory_order_relaxed), tlp = mix->lp_a.load(std::memory_order_relaxed);
        const float k = 1.0f - std::exp(-1.0f / (0.03f * float(kOutRate)));
        // (the low-pass's coefficient from its cut-off; 0 = open)
        const float want = tlp > 0.0f ? 1.0f - std::exp(-6.2831853f * tlp / float(kOutRate)) : 1.0f;
        for (size_t i = 0; i < n; ++i) {
            ga += (ta - ga) * k; gb += (tb - gb) * k; lp += (want - lp) * k;
            float sa = tap(A, pa, ch);
            z1 += (sa - z1) * lp; z2 += (z1 - z2) * lp; sa = z2;
            out[i] = sa * ga + tap(B, pb, ch) * gb;
        }
        at_a.store(pa, std::memory_order_relaxed);
        ack.store(g, std::memory_order_release);
        return n;
    }
};
size_t read_cb(void* u, float* out, size_t n) { return static_cast<Reader*>(u)->read(out, n); }

struct Music {
    bool index_read = false;
    bp::Track tracks[bp::kSlots];
    bool have[bp::kSlots] = {};
    std::shared_ptr<Loaded> loaded[bp::kSlots];
    std::future<std::shared_ptr<Loaded>> job[bp::kSlots];
    bool failed[bp::kSlots] = {};
    struct Retired { std::shared_ptr<Loaded> l; uint32_t gen; };
    std::vector<Retired> retired;
    Mix mix; Reader rd[2];
    uint32_t snd[2] = { 0, 0 };
    bp::Deck deck;
    float fade = 0.0f;             // in and out with the distance
    float lounge = 1.0f;           // the day track's own fall-off away from the bar (1 = none)
    double local_s = 0.0, check_t = 0.0;
    BeachPartyNow now;
};
Music& M() { static Music m; return m; }

void read_index(Music& S) {
    S.index_read = true;
    if (FILE* fp = std::fopen("assets/music/beach_party.txt", "r")) {
        char line[320];
        while (std::fgets(line, sizeof(line), fp)) {
            bp::Track t;
            if (bp::parse_track(line, t)) { S.tracks[t.slot] = t; S.have[t.slot] = true; }
        }
        std::fclose(fp);
    }
    if (!S.have[bp::Day]) {         // (no index: the second pass's one track, as it was - 85 s of a 102 bpm bossa at 24 kHz)
        bp::Track t; t.slot = bp::Day; t.file = "low_tide_bossa.wav"; t.title = "Low Tide Bossa"; t.bpm = 102.0f; t.bars = 36; t.rate = 24000; t.channels = 1;
        t.lead = 7200; t.loop = uint64_t(36.0 * 4.0 * 60.0 / 102.0 * 24000.0);
        S.tracks[bp::Day] = t; S.have[bp::Day] = true;
        log::warnf("[beach] assets/music/beach_party.txt missing - the bar has its day track only (blender -b --python tools/music/make_party_music.py)");
    }
}
// which track a slot plays (its own, or the day's where the file is missing)
bp::Slot playable(const Music& S, bp::Slot s) { return s == bp::Off ? bp::Off : S.have[s] && !S.failed[s] ? s : bp::Day; }

std::shared_ptr<Loaded> load(bp::Track t) {
    jobs::Background bg;
    auto L = std::make_shared<Loaded>();
    L->t = t;
    int rate = 0, ch = 0; std::vector<int16_t> all;
    if (!AudioEngine::decode_file(("assets/music/" + t.file).c_str(), rate, ch, all) || rate != t.rate || ch < 1) return nullptr;
    const uint64_t frames_all = all.size() / size_t(ch);
    if (t.lead + t.loop > frames_all) {
        if (t.lead >= frames_all) return nullptr;
        L->t.loop = t.loop = frames_all - t.lead;
    }
    L->t.channels = ch;
    uint64_t n = t.loop;
    // A LOOP THAT WAS NOT MADE AS ONE (the day's track: it ends in a fade): its last bar is laid over its first
    // (equal power, a bar long - so the beat goes on in time) and the loop is a bar shorter.
    const uint64_t bar = t.bars > 1 ? t.loop / uint64_t(t.bars) : 0;
    const bool cross = t.slot == bp::Day && t.file.size() > 4 && t.file.compare(t.file.size() - 4, 4, ".wav") == 0 && bar > 0;
    if (cross) n -= bar;
    L->pcm.resize(size_t(n + 1) * size_t(ch));
    for (uint64_t i = 0; i < n; ++i)
        for (int c = 0; c < ch; ++c) {
            float v = float(all[size_t(t.lead + i) * size_t(ch) + size_t(c)]);
            if (cross && i < bar) {
                const float w = float(i) / float(bar), a = std::sin(w * 1.5707963f), b = std::cos(w * 1.5707963f);
                v = v * a + float(all[size_t(t.lead + n + i) * size_t(ch) + size_t(c)]) * b;
            }
            L->pcm[size_t(i) * size_t(ch) + size_t(c)] = int16_t(glm::clamp(v, -32767.0f, 32767.0f));
        }
    for (int c = 0; c < ch; ++c) L->pcm[size_t(n) * size_t(ch) + size_t(c)] = L->pcm[size_t(c)];
    L->frames = n; L->t.loop = n;
    if (cross) L->t.bars = t.bars - 1;
    return L;
}
}  // namespace

const BeachPartyNow& beach_party_now() { return M().now; }

// Every frame (npc_world.cpp, beside the beach people's hours). `place`: the speakers' middle; `there`: the
// beach is in this world (home, placed); `hours`, `fair`: the clock and the weather the beach's people keep;
// `session_s`: the session's clock in seconds (< 0: a game alone - its own clock counts).
void beach_music_tick(WorldSound* ws, bool there, glm::vec3 place, glm::vec3 eye, float hours, float fair, double session_s, float dt) {
    static const bool off = std::getenv("VIBE_NO_BEACH_MUSIC") != nullptr;          // the bar's music is silent (the beat, the lights and the dancers go on)
    static const bool lg = std::getenv("VIBE_LOG_BEACH") != nullptr;
    Music& S = M();
    if (!S.index_read) read_index(S);
    {   // (a real clock, not the sum of the frames: the sound card plays in real time whatever the game's pace)
        static const auto t0 = std::chrono::steady_clock::now();
        S.local_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); (void)dt;
    }
    const double clock = session_s >= 0.0 ? session_s : S.local_s;
    const float d = there ? glm::distance(eye, place) : 1e9f;
    const bp::Slot want = there ? playable(S, bp::slot_in_weather(hours, fair)) : bp::Off;
    const bp::Slot was = S.deck.lead();
    S.deck.step(want, dt);
    // ---- the beat, for the lights and the dancers (whether or not anything is heard)
    {
        BeachPartyNow& N = S.now;
        const bp::Slot lead = S.deck.lead();
        N.slot = lead; N.hours = hours; N.fair = fair; N.there = there;
        N.level = S.deck.level();
        N.energy = bp::energy_of(lead) * (S.deck.fading ? 0.6f + 0.4f * std::abs(2.0f * S.deck.t - 1.0f) : 1.0f);
        if (lead != bp::Off) {
            const bp::Track& t = S.tracks[lead];
            N.beat = bp::beat_at(double(bp::loop_pos(clock, t)) / double(t.rate), t.true_bpm());
            N.title = t.title.c_str();
        } else { N.beat = bp::Beat{}; N.title = ""; }
        N.clock_s = clock;
    }
    if (lg && S.deck.lead() != was)
        log::infof("[beach] %.2f h: the music is now %s%s%s", double(hours), bp::slot_name(S.deck.lead()), S.deck.lead() != bp::Off ? " - " : "", S.deck.lead() != bp::Off ? S.tracks[S.deck.lead()].title.c_str() : "");
    if (!ws || off) return;
    // ---- the samples: this track, the incoming one, and the next of the programme a little before its hour
    bool need[bp::kSlots] = {};
    if (d < kIn) {
        if (S.deck.a != bp::Off) need[S.deck.a] = true;
        if (S.deck.b != bp::Off) need[S.deck.b] = true;
        if (const bp::Slot nx = playable(S, bp::slot_in_weather(hours + 0.03f, fair)); nx != bp::Off) need[nx] = true;
    }
    for (int s = 0; s < bp::kSlots; ++s) {
        if (S.job[s].valid() && S.job[s].wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            S.loaded[s] = S.job[s].get();
            if (!S.loaded[s]) { S.failed[s] = true; log::warnf("[beach] the bar's track %s could not be read", S.tracks[s].file.c_str()); }
            else if (lg) log::infof("[beach] the bar's music in: %s (%s), %.1f s, %.2f bpm, %d Hz x %d", S.loaded[s]->t.title.c_str(), bp::slot_name(bp::Slot(s)), S.loaded[s]->t.seconds(), S.loaded[s]->t.true_bpm(), S.loaded[s]->t.rate, S.loaded[s]->t.channels);
        }
        if (need[s] && !S.loaded[s] && !S.job[s].valid() && !S.failed[s] && S.have[s])
            S.job[s] = std::async(std::launch::async, load, S.tracks[s]);
    }
    // (the day's track loops a bar shorter than its file says: the beat's table follows what was loaded)
    if (S.loaded[bp::Day] && S.tracks[bp::Day].loop != S.loaded[bp::Day]->t.loop) S.tracks[bp::Day] = S.loaded[bp::Day]->t;
    // ---- the two streams
    const bool audible = d < kShape.hear_m + 15.0f && (S.deck.a != bp::Off || S.deck.fading);
    S.fade = glm::clamp(S.fade + (audible ? dt : -dt) / 2.0f, 0.0f, 1.0f);
    {   // THE LOUNGE TRACK STAYS AT THE BAR (2026-12-10): by day the music is for the bar's guests - beyond 18 m of the
        // speakers it sinks a further 8 dB by 60 m (on top of the shape every track has); the DJ's set carries as before.
        const float k = glm::clamp((d - 18.0f) / 42.0f, 0.0f, 1.0f);
        const float want = S.deck.a == bp::Day && !S.deck.fading ? std::pow(10.0f, -8.0f * k / 20.0f) : 1.0f;
        S.lounge += (want - S.lounge) * glm::clamp(dt / 1.0f, 0.0f, 1.0f);
    }
    const Loaded* A = S.deck.a != bp::Off && S.loaded[S.deck.a] ? S.loaded[S.deck.a].get() : nullptr;
    const Loaded* B = S.deck.b != bp::Off && S.loaded[S.deck.b] ? S.loaded[S.deck.b].get() : nullptr;
    auto frames_at = [&](const Loaded* L) { return L ? double(bp::loop_pos(clock, L->t)) : 0.0; };
    const bool changed = A != S.mix.a.load(std::memory_order_relaxed) || B != S.mix.b.load(std::memory_order_relaxed);
    if (changed) {
        const Loaded* oa = S.mix.a.load(std::memory_order_relaxed);
        S.mix.a.store(A, std::memory_order_release); S.mix.b.store(B, std::memory_order_release);
        const uint32_t g = S.mix.gen.fetch_add(1, std::memory_order_acq_rel) + 1;
        // (the incoming track's place by the clock; the playing one keeps its own unless it is new)
        if (!(A && A == oa)) { S.mix.seek_a.store(frames_at(A), std::memory_order_relaxed); S.mix.seek_b.store(frames_at(B), std::memory_order_relaxed); S.mix.seek_seq.fetch_add(1, std::memory_order_release); }
        // what is no longer needed is let go once both readers have seen the change
        for (int s = 0; s < bp::kSlots; ++s)
            if (S.loaded[s] && !need[s] && S.loaded[s].get() != A && S.loaded[s].get() != B) { S.retired.push_back({ std::move(S.loaded[s]), g }); S.loaded[s].reset(); }
    }
    S.mix.ga.store(A ? S.deck.gain_a() : 0.0f, std::memory_order_relaxed);
    S.mix.gb.store(B ? S.deck.gain_b() : 0.0f, std::memory_order_relaxed);
    S.mix.lp_a.store(S.deck.lowpass_a(), std::memory_order_relaxed);
    const bool run = S.snd[0] != 0;
    if (!run && audible && A) {
        S.mix.seek_a.store(frames_at(A), std::memory_order_relaxed); S.mix.seek_b.store(frames_at(B), std::memory_order_relaxed); S.mix.seek_seq.fetch_add(1, std::memory_order_release);
        for (int c = 0; c < 2; ++c) {
            S.rd[c].mix = &S.mix; S.rd[c].ch = c;
            S.snd[c] = ws->stream_start(c == 0 ? "beach bar L" : "beach bar R", read_cb, &S.rd[c], kOutRate, kShape);
        }
        S.check_t = clock + 2.0;
        if (lg) log::infof("[beach] the bar's music plays: %s at %.1f s of its loop (%.0f m off)", A->t.title.c_str(), frames_at(A) / double(A->t.rate), double(d));
    }
    if (S.snd[0]) {
        for (int c = 0; c < 2; ++c)
            ws->stream_update(S.snd[c], place + glm::vec3(c == 0 ? kSpeakerHalf : -kSpeakerHalf, 0.0f, 0.0f), glm::vec3(0.0f), kLevel * 0.7071f * S.deck.level() * S.fade * S.lounge);
        // where the playing track should be by the clock: looked at every two seconds (a stream runs by the sound card's clock)
        if (A && clock > S.check_t && !S.deck.fading) {
            S.check_t = clock + 2.0;
            const double is = S.rd[0].at_a.load(std::memory_order_relaxed), should = frames_at(A);
            double off_s = (is - should) / double(A->t.rate); const double len = A->t.seconds();
            if (off_s > 0.5 * len) off_s -= len; if (off_s < -0.5 * len) off_s += len;
            if (std::abs(off_s) > 0.12) {
                S.mix.seek_a.store(should, std::memory_order_relaxed); S.mix.seek_b.store(frames_at(B), std::memory_order_relaxed); S.mix.seek_seq.fetch_add(1, std::memory_order_release);
                if (lg) log::infof("[beach] the bar's music set to the clock (it was %.2f s off)", off_s);
            }
        }
        if ((S.fade <= 0.0f && !audible) || d > kOut) {
            for (int c = 0; c < 2; ++c) { ws->stream_stop(S.snd[c]); S.snd[c] = 0; }
            if (lg) log::infof("[beach] the bar's music stops (%.0f m off, %s)", double(d), bp::slot_name(S.deck.a));
        }
    }
    // ---- let go
    if (!S.snd[0]) {
        S.retired.clear();
        if (d > kOut) for (int s = 0; s < bp::kSlots; ++s) if (S.loaded[s] && !S.job[s].valid()) { S.loaded[s].reset(); S.mix.a.store(nullptr); S.mix.b.store(nullptr); }
    } else {
        const uint32_t seen = std::min(S.rd[0].ack.load(std::memory_order_acquire), S.rd[1].ack.load(std::memory_order_acquire));
        for (size_t i = 0; i < S.retired.size();)
            if (int32_t(seen - S.retired[i].gen) >= 0) { S.retired[i] = std::move(S.retired.back()); S.retired.pop_back(); } else ++i;
    }
}
// (shutdown: the streams must not outlive the samples)
void beach_music_stop(WorldSound* ws) {
    Music& S = M();
    for (int c = 0; c < 2; ++c) { if (S.snd[c] && ws) ws->stream_stop(S.snd[c]); S.snd[c] = 0; }
    for (int s = 0; s < bp::kSlots; ++s) if (S.job[s].valid()) S.job[s].wait();
}
}  // namespace vibe
