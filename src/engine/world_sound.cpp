// World sound (world_sound.h).
#include "engine/world_sound.h"
#include "engine/cpu_prof.h"

#include "engine/live_engine.h"
#include "engine/log.h"
#include "engine/sound_space.h"

#include <glm/glm.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace vibe {

namespace {
constexpr float kLiveFadeS   = 0.25f;       // loops <-> live: cross-faded over this long
constexpr float kLiveGain    = 1.0f;        // the live engine against its loops (both are levelled alike)
constexpr float kIdleThrottle = 0.05f;      // a closed pedal is not a shut throttle: the engine idles
constexpr float kBlockEveryS = 0.5f;
constexpr float kOwnLiveHz   = 9000.0f;     // the own car's live engine, ridden: at least this open (its cabin is its own - car_voice.h)        // a voice's line to the listener is looked at this often
constexpr float kDeg = 57.29578f;

size_t live_read(void* user, float* out, size_t frames) { return static_cast<LiveEngine*>(user)->read(out, frames); }
}  // namespace

struct WorldSound::Entry {
    Sound s;
    uint32_t h = 0;             // AudioEngine's handle (engine, source or tracked voice)
    uint32_t stream = 0;        // an engine's live stream
    int   set = -1;             // an engine's set
    sound_space::Shape shape;
    float live_mix = 0.0f;      // 0 loops .. 1 live
    float block_wait = 0.0f;
    bool  spatial = false;      // placed by the spatialiser (it says what is heard); else by this class
    bool  natural = false;      // a shot with the mixer's own distance law
};

struct WorldSound::Live {
    std::unique_ptr<LiveEngine> eng;
    int set = -1;
    uint32_t user = 0;          // the engine sound that has it
    bool own = false;           // ... and that is the player's own car
    bool tried = false, told = false;
    unsigned under_seen = 0;    // its underruns at the last look (the budget)
    unsigned under_log = 0;     // ... at the last log line
    bool demoted = false;       // the budget sends its car back to the loops (cleared when it rests)
    uint64_t since = 0;         // when it was taken (the newest other goes first)
};

WorldSound::WorldSound(AudioEngine& audio) : audio_(audio) {
    no_live_ = std::getenv("VIBE_NO_LIVE_ENGINE") != nullptr;
    if (const char* e = std::getenv("VIBE_LIVE_ENGINES")) max_live_ = std::clamp(std::atoi(e), 1, 12);
    if (const char* e = std::getenv("VIBE_LIVE_BUDGET")) budget_cores_ = std::clamp(float(std::atof(e)), 0.3f, 16.0f);
    others_allowed_ = max_live_ - 1;
    if (const char* e = std::getenv("VIBE_LOG_WORLD_SOUND")) { log_every_ = float(std::atof(e)); if (log_every_ < 0.1f) log_every_ = 2.0f; }
    log::infof("[world-sound] the world's sounds in one list; live engines %s", !LiveEngine::available() ? "not built in (loops play)" : no_live_ ? "switched off (VIBE_NO_LIVE_ENGINE)" : "for the driven car");
}

WorldSound::~WorldSound() {
    // (a stream is stopped before its engine goes: the audio thread reads from it)
    for (auto& e : entries_) if (e->stream) audio_.stream_stop(e->stream);
    live_.clear();
}

WorldSound::Entry* WorldSound::entry(uint32_t id) {
    if (!id) return nullptr;
    for (auto& e : entries_) if (e->s.id == id) return e.get();
    return nullptr;
}
const WorldSound::Entry* WorldSound::entry(uint32_t id) const { return const_cast<WorldSound*>(this)->entry(id); }
const WorldSound::Sound* WorldSound::find(uint32_t id) const { const Entry* e = entry(id); return e ? &e->s : nullptr; }

WorldSound::Entry& WorldSound::add(Kind kind, std::string name) {
    entries_.push_back(std::make_unique<Entry>());
    Entry& e = *entries_.back();
    e.s.id = next_id_++;
    if (next_id_ == 0) next_id_ = 1;
    e.s.kind = kind;
    e.s.name = std::move(name);
    e.block_wait = kBlockEveryS * float(e.s.id % 8u) / 8.0f;
    return e;
}

void WorldSound::drop(uint32_t id) {
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i]->s.id == id) { entries_[i] = std::move(entries_.back()); entries_.pop_back(); return; }
}

// Where a sound is from the listener: distance, bearing, elevation - and, for one the
// spatialiser does not place, the side it is on and what is between.
void WorldSound::place(Entry& e, glm::vec3 pos, glm::vec3 vel, float level) {
    Sound& s = e.s;
    s.pos = pos; s.vel = vel; s.level = level;
    const glm::vec3 to = pos - ear_;
    s.distance = glm::length(to);
    const glm::vec3 dir = s.distance > 1.0e-3f ? to / s.distance : front_;
    s.bearing_deg = std::atan2(glm::dot(dir, right_), glm::dot(dir, front_)) * kDeg;
    s.elevation_deg = std::asin(std::clamp(dir.y, -1.0f, 1.0f)) * kDeg;
    if (e.spatial) return;
    s.pan = sound_space::ears(glm::dot(dir, right_), glm::dot(dir, front_), s.distance).pan;
    e.block_wait -= dt_;
    // (a tracked voice has its node, which looked already: taken from there, not asked again)
    if (AudioEngine::Heard hv; s.kind == Kind::Voice && audio_.voice_heard(e.h, hv)) { s.blocked = hv.occlusion; s.between = hv.between; s.lowpass_hz = hv.cutoff_hz < 19000.0f ? hv.cutoff_hz : 0.0f; s.out_rms = hv.out_rms; }
    else if (e.block_wait <= 0.0f) { e.block_wait = kBlockEveryS; const sound_occl::Result r = audio_.occlusion_at(pos); s.blocked = r.blocked; s.between = r.what; }
    s.gain = e.natural ? level / (std::max)(s.distance, 1.0f) : level;
}

void WorldSound::heard(Entry& e, const AudioEngine::Heard& h) {
    Sound& s = e.s;
    s.gain = h.gain; s.lowpass_hz = h.cutoff_hz; s.doppler = h.doppler; s.pan = h.pan; s.reverb = h.send; s.blocked = h.occlusion; s.between = h.between;
    s.out_rms = h.out_rms;
}

void WorldSound::set_listener(glm::vec3 pos, glm::vec3 forward) {
    audio_.set_listener(pos, forward);
    ear_ = pos;
    const glm::vec3 flat(forward.x, 0.0f, forward.z);
    if (glm::dot(flat, flat) > 0.0025f) { front_ = glm::normalize(flat); right_ = glm::vec3(-front_.z, 0.0f, front_.x); }
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    dt_ = std::clamp(std::chrono::duration<float>(now - last).count(), 0.001f, 0.1f);
    last = now;

    // Time passes: a shot ends, a voice that ran out is gone, what stays is placed again (the
    // listener moved).
    for (size_t i = 0; i < entries_.size();) {
        Entry& e = *entries_[i];
        e.s.age_s += dt_;
        if (e.s.left_s >= 0.0f) e.s.left_s = (std::max)(e.s.left_s - dt_, 0.0f);
        const bool over = (e.s.kind == Kind::Shot && e.s.left_s <= 0.0f) || (e.s.kind == Kind::Voice && !audio_.voice_playing(e.h));
        if (over) { entries_[i] = std::move(entries_.back()); entries_.pop_back(); continue; }
        if (!e.spatial) place(e, e.s.pos, e.s.vel, e.s.level);
        ++i;
    }
    live_budget();
    list_.clear();
    for (const auto& e : entries_) list_.push_back(e->s);
    std::sort(list_.begin(), list_.end(), [](const Sound& a, const Sound& b) { return a.distance < b.distance; });

    if (log_every_ > 0.0f && (log_wait_ -= dt_) <= 0.0f) {
        log_wait_ = log_every_;
        static const char* kKind[] = { "engine", "source", "voice", "shot" };
        const LiveCost lc = live_cost();
        log::infof("[world-sound] %zu active; live engines %d (%d sounding, %.0f%% of a core, %u gaps)", list_.size(), lc.engines, lc.sounding, double(lc.core_share) * 100.0, lc.underruns);
        for (const auto& l : live_) {       // (each live engine: whose, what it costs, its gaps since the last line)
            const unsigned u = l->eng->underruns();
            log::infof("[world-sound]   live %-10s %-6s cost %3.0f%%  gaps %u (+%u)", size_t(l->set) < set_names_.size() ? set_names_[size_t(l->set)].c_str() : "?",
                       !l->user ? "rests" : l->own ? "OWN" : "other", double(l->eng->cost()) * 100.0, u, u - l->under_log);
            l->under_log = u;
        }
        for (const Sound& s : list_)
            log::infof("[world-sound]   #%u %-6s %-18s %6.1f m  bearing %+4.0f  up %+3.0f  pan %+.2f  between %.2f (%s)  gain %.4f  OUT %6.1f dBFS  low-pass %5.0f Hz  doppler %.3f  echo %.4f  level %.2f%s%s%s",
                       s.id, kKind[size_t(s.kind)], s.name.c_str(), double(s.distance), double(s.bearing_deg), double(s.elevation_deg), double(s.pan), double(s.blocked),
                       sound_occl::letters(s.between).c_str(), double(s.gain), s.out_rms > 1.0e-6f ? 20.0 * std::log10(double(s.out_rms)) : -120.0,double(s.lowpass_hz), double(s.doppler), double(s.reverb), double(s.level), s.ridden ? "  ridden" : "", s.live ? "  LIVE" : "",
                       s.kind == Kind::Engine ? ("  " + std::to_string(int(s.rpm)) + " rpm, load " + std::to_string(int(s.load * 100.0f)) + "%").c_str() : "");
    }
}

// ---------------------------------------------------------------------------------------
// Engines.
int WorldSound::engine_set_load(std::string_view list_file) {
    std::string p(list_file);
    const size_t a = p.find_last_of("/\\") + 1, b = p.find_last_of('.');
    const std::string kind = p.substr(a, b > a ? b - a : std::string::npos);
    for (size_t i = 0; i < set_names_.size(); ++i) if (set_names_[i] == kind) return int(i);
    const int set = audio_.engine_set_load(list_file);
    if (set < 0) return set;
    if (set_names_.size() <= size_t(set)) set_names_.resize(size_t(set) + 1);
    set_names_[size_t(set)] = kind;
    return set;
}

// A live engine of a kind for the sound `id`: the one it has; or one of the kind that rests;
// or (make) a new one - its script compiled on its own thread - if the player's own asks, or
// fewer than max_live_ sound and the kind has fewer than three.
WorldSound::Live* WorldSound::live_for(int set, uint32_t id, bool make, bool own) {
    CPU_SCOPE("+snd-live-for");
    if (set < 0 || no_live_ || !LiveEngine::available()) return nullptr;
    Live* rest = nullptr;
    int others = 0, of_kind = 0;
    for (auto& l : live_) {
        if (l->user && !l->own) ++others;
        if (l->set != set) continue;
        ++of_kind;
        if (id && l->user == id) return l.get();
        if (!l->user && !rest) rest = l.get();
    }
    if (!make) return nullptr;
    if (!own && id && others >= others_allowed_) return nullptr;       // (the budget: live_budget)
    if (!rest) {
        if (!own && of_kind >= (id ? 3 : 1)) return nullptr;
        const std::string script = "assets/engine_sim/" + (size_t(set) < set_names_.size() ? set_names_[size_t(set)] : std::string()) + ".mr";
        auto l = std::make_unique<Live>();
        l->set = set;
        { CPU_SCOPE("+snd-live-create"); l->eng = LiveEngine::create(script); }
        if (!l->eng) {
            static std::string told;
            if (told.find(script) == std::string::npos) { told += script; log::warnf("[world-sound] no engine script %s: the loops play", script.c_str()); }
            return nullptr;
        }
        live_.push_back(std::move(l));
        rest = live_.back().get();
    }
    static uint64_t taken = 0;
    rest->user = id;
    rest->own = own;
    rest->demoted = false;
    rest->since = ++taken;
    rest->under_seen = rest->eng->underruns();
    { CPU_SCOPE("+snd-live-prio"); rest->eng->set_priority(own); }
    return rest;
}

void WorldSound::live_release(uint32_t id) { CPU_SCOPE("+snd-live-release"); for (auto& l : live_) if (l->user == id) { l->user = 0; if (l->own) l->eng->set_priority(false); l->own = false; l->demoted = false; } }

// THE BUDGET of the live engines (world_sound.h): the player's own engine first. Twice a second:
// the gaps each sounding engine had since the last look and what they cost together.
void WorldSound::live_budget() {
    if ((budget_wait_ -= dt_) > 0.0f) return;
    const float step = 0.5f - budget_wait_;
    budget_wait_ = 0.5f;
    unsigned own_gaps = 0;
    float cost = 0.0f;
    int others = 0;
    Live* newest = nullptr;
    for (auto& l : live_) {
        const unsigned u = l->eng->underruns();
        const unsigned d = u - l->under_seen;
        l->under_seen = u;
        if (!l->user) continue;
        cost += l->eng->cost();
        if (l->own) { own_gaps += d; continue; }
        if (l->demoted) continue;
        ++others;
        if (!newest || l->since > newest->since) newest = l.get();
        if (d > 2) {        // (an other car that misses samples itself: back to its loops - it would sound broken)
            l->demoted = true; --others;
            log::infof("[world-sound] budget: live %s missed %u blocks in 0.5 s - back to its loops", size_t(l->set) < set_names_.size() ? set_names_[size_t(l->set)].c_str() : "?", d);
        }
    }
    if (own_gaps > 0 || cost > budget_cores_) {
        calm_s_ = 0.0f;
        const int before = others_allowed_;
        others_allowed_ = (std::max)(0, (std::min)(others_allowed_, others) - 1);
        if (newest && !newest->demoted && others > others_allowed_) newest->demoted = true;
        if (before != others_allowed_)
            log::infof("[world-sound] budget: own engine missed %u blocks, live engines cost %.0f%% of a core (budget %.0f%%) - other cars live: at most %d", own_gaps, double(cost) * 100.0, double(budget_cores_) * 100.0, others_allowed_);
    } else if ((calm_s_ += step) >= 8.0f && others_allowed_ < max_live_ - 1 && cost < 0.7f * budget_cores_) {
        calm_s_ = 0.0f;
        ++others_allowed_;
        log::infof("[world-sound] budget: 8 s without a gap, live engines cost %.0f%% - other cars live: at most %d", double(cost) * 100.0, others_allowed_);
    }
}

void WorldSound::engine_prewarm(int set) { live_for(set, 0, true, false); }

bool WorldSound::live_ready(int set) const {
    if (set < 0 || no_live_ || !LiveEngine::available()) return true;
    bool any = false;
    for (const auto& l : live_) if (l->set == set) { any = true; if (l->eng->ready() || l->eng->failed()) return true; }
    (void)any;
    return false;       // (none made yet, or still compiling: the caller warms one, and waits at most a few seconds)
}

uint32_t WorldSound::engine_start(int set, sound_space::Shape shape, std::string name) {
    CPU_SCOPE("+snd-eng-start");
    const uint32_t h = audio_.engine_start(set, shape);
    if (!h) return 0;
    if (name.empty() && size_t(set) < set_names_.size()) name = set_names_[size_t(set)];
    Entry& e = add(Kind::Engine, std::move(name));
    e.h = h; e.set = set; e.shape = shape; e.spatial = true;
    return e.s.id;
}

AudioEngine::Heard WorldSound::engine_update(uint32_t id, glm::vec3 pos, glm::vec3 vel, float rpm, float load, float level, float ridden_hz, bool simple, bool live, const LiveEngine::Control* ctl) {
    Entry* ep = entry(id);
    if (!ep) return {};
    Entry& e = *ep;
    place(e, pos, vel, level);
    e.s.rpm = rpm; e.s.load = load; e.s.ridden = ridden_hz > 0.0f;

    // Its live engine, if it asks for one and one is to be had.
    if (ctl) live = true;
    const bool own = live && (ridden_hz > 0.0f || ctl);
    // (an other car the budget sent back: its loops, the live engine fading out - live_budget)
    if (!own && live) for (const auto& l : live_) if (l->user == id && l->demoted) { live = false; break; }
    if (!live && !e.stream) live_release(id);
    Live* L = (live || e.stream) ? live_for(e.set, id, live, own) : nullptr;
    bool on = false;
    // (the player's own vehicle is never its loops: while its engine is still being made -
    // only if it was not warmed, about a second - it is silent, then it starts)
    const bool own_wait = own && L && !L->eng->failed() && !L->eng->ready();
    if (L) {
        if (L->eng->failed()) {
            if (!L->told) { L->told = true; log::warnf("[world-sound] live engine %s: %s - the loops play", e.s.name.c_str(), L->eng->info().c_str()); }
        } else if (L->eng->ready()) {
            if (!L->told) { L->told = true; log::infof("[world-sound] live engine %s: %s, on its own thread", e.s.name.c_str(), L->eng->info().c_str()); }
            if (live) {
                if (ctl) {
                    LiveEngine::Control c = *ctl;
                    c.throttle = kIdleThrottle + (1.0f - kIdleThrottle) * std::clamp(c.throttle, 0.0f, 1.0f);
                    L->eng->control(c);
                } else L->eng->drive(rpm, kIdleThrottle + (1.0f - kIdleThrottle) * std::clamp(load, 0.0f, 1.0f));
                if (!e.stream) { CPU_SCOPE("+snd-stream-start"); L->eng->fresh(); e.stream = audio_.stream_start(live_read, L->eng.get(), LiveEngine::kRate, e.shape); }
                on = e.stream != 0;
            }
        }
    }
    if (on && own && e.s.age_s < 0.5f) e.live_mix = 1.0f;       // (a voice that begins live begins live: nothing of the loops)
    e.live_mix += ((on ? 1.0f : 0.0f) - e.live_mix) * (std::min)(1.0f, dt_ / kLiveFadeS);
    if (!on && e.live_mix < 0.01f) e.live_mix = 0.0f;
    e.s.live = e.live_mix > 0.5f;

    // (equal power through the change-over)
    const float g_loops = std::cos(e.live_mix * 1.5707963f), g_live = std::sin(e.live_mix * 1.5707963f);
    AudioEngine::Heard h;
    { CPU_SCOPE("+snd-eng-loops"); h = audio_.engine_update(e.h, pos, vel, rpm, load, own_wait ? 0.0f : level * g_loops, ridden_hz, simple); }
    if (e.stream) {
        AudioEngine::Heard hl;
        // (the own car's live engine shapes its cabin itself - car_voice.h CabinShaper: its stream is not dulled as the loops are)
        const float live_hz = ctl && ridden_hz > 0.0f ? (std::max)(ridden_hz, kOwnLiveHz) : ridden_hz;
        { CPU_SCOPE("+snd-stream-upd"); hl = audio_.stream_update(e.stream, pos, vel, level * g_live * kLiveGain, live_hz); }
        const float out = std::sqrt(h.out_rms * h.out_rms + hl.out_rms * hl.out_rms);      // (the loops' voice and the live one's, as energy)
        if (e.live_mix <= 0.0f && hl.gain < sound_space::kFloor) {       // back on its loops, and silent: the engine rests
            { CPU_SCOPE("+snd-stream-stop"); audio_.stream_stop(e.stream); } e.stream = 0;
            live_release(id);
        } else if (hl.gain > h.gain) {
            const float loops = h.gain;
            h = hl; h.gain = (std::max)(hl.gain, loops);
        }
        h.out_rms = out;
    }
    heard(e, h);
    return h;
}

void WorldSound::engine_stop(uint32_t id) {
    CPU_SCOPE("+snd-eng-stop");
    Entry* e = entry(id);
    if (!e) return;
    if (e->stream) audio_.stream_stop(e->stream);
    live_release(id);
    audio_.engine_stop(e->h);
    drop(id);
}

WorldSound::LiveCost WorldSound::live_cost() const {
    LiveCost c;
    for (const auto& l : live_) {
        ++c.engines;
        if (l->user) { ++c.sounding; c.core_share += l->eng->cost(); }
        c.underruns += l->eng->underruns();
    }
    return c;
}

uint32_t WorldSound::stream_start(std::string name, AudioEngine::StreamRead read, void* user, int rate, sound_space::Shape shape) {
    const uint32_t h = audio_.stream_start(read, user, rate, shape);
    if (!h) return 0;
    Entry& e = add(Kind::Engine, std::move(name));
    e.stream = h; e.shape = shape; e.spatial = true; e.s.live = true;
    return e.s.id;
}

AudioEngine::Heard WorldSound::stream_update(uint32_t id, glm::vec3 pos, glm::vec3 vel, float level, float ridden_hz) {
    Entry* e = entry(id);
    if (!e || e->h) return {};
    place(*e, pos, vel, level);
    e->s.ridden = ridden_hz > 0.0f;
    const AudioEngine::Heard h = audio_.stream_update(e->stream, pos, vel, level, ridden_hz);
    heard(*e, h);
    return h;
}

void WorldSound::stream_stop(uint32_t id) {
    Entry* e = entry(id);
    if (!e || e->h) return;
    audio_.stream_stop(e->stream);
    drop(id);
}

// ---------------------------------------------------------------------------------------
// Sources.
uint32_t WorldSound::source_start(ClipID clip, sound_space::Shape shape, bool loop, float start_s) {
    CPU_SCOPE("+snd-src-start");
    const uint32_t h = audio_.source_start(clip, shape, loop, start_s);
    if (!h) return 0;
    Entry& e = add(Kind::Source, audio_.clip_name(clip));
    e.h = h; e.shape = shape; e.spatial = true;
    if (!loop) e.s.left_s = (std::max)(audio_.clip_seconds(clip) - start_s, 0.0f);
    return e.s.id;
}

AudioEngine::Heard WorldSound::source_update(uint32_t id, glm::vec3 pos, glm::vec3 vel, float level, float pitch) {
    Entry* e = entry(id);
    if (!e) return {};
    place(*e, pos, vel, level);
    const AudioEngine::Heard h = audio_.source_update(e->h, pos, vel, level, pitch);
    heard(*e, h);
    return h;
}

void WorldSound::source_stop(uint32_t id) {
    CPU_SCOPE("+snd-src-stop");
    Entry* e = entry(id);
    if (!e) return;
    audio_.source_stop(e->h);       // (it fades out in the audio engine; it is no longer one of the world's sounds)
    drop(id);
}

// ---------------------------------------------------------------------------------------
// Voices.
uint32_t WorldSound::play_tracked(ClipID clip, glm::vec3 pos, float volume, float rate, float start_s) {
    const uint32_t h = audio_.play_tracked(clip, pos, volume, rate, start_s);
    if (!h) return 0;
    Entry& e = add(Kind::Voice, audio_.clip_name(clip));
    e.h = h;
    e.block_wait = 0.0f;
    place(e, pos, glm::vec3(0.0f), volume);
    return e.s.id;
}

void WorldSound::set_voice(uint32_t id, glm::vec3 pos, float volume) {
    Entry* e = entry(id);
    if (!e) return;
    const glm::vec3 vel = (pos - e->s.pos) / (std::max)(dt_, 0.001f);
    audio_.set_voice(e->h, pos, volume);
    e->s.vel = glm::length(vel) < 2000.0f ? vel : glm::vec3(0.0f);
    e->s.pos = pos; e->s.level = volume;
}

void  WorldSound::set_voice_tone(uint32_t id, float gain, float lowpass_hz) { if (const Entry* e = entry(id)) audio_.set_voice_tone(e->h, gain, lowpass_hz); }
void  WorldSound::set_voice_rate(uint32_t id, float rate) { if (const Entry* e = entry(id)) audio_.set_voice_rate(e->h, rate); }
float WorldSound::voice_time(uint32_t id) const { const Entry* e = entry(id); return e ? audio_.voice_time(e->h) : 0.0f; }
bool  WorldSound::voice_playing(uint32_t id) const { const Entry* e = entry(id); return e && audio_.voice_playing(e->h); }
void  WorldSound::stop_voice(uint32_t id, float fade_s) {
    Entry* e = entry(id);
    if (!e) return;
    audio_.stop_voice(e->h, fade_s);
    drop(id);
}

// ---------------------------------------------------------------------------------------
// Shots.
void WorldSound::play_at(ClipID clip, glm::vec3 pos, float volume, float pitch_jitter, float volume_jitter) {
    // (what is between: quieter - as every source of the spatialiser is; this voice has no
    // low-pass of its own, so the loudness is the band between the two the obstacles left)
    const sound_occl::Result occ = audio_.occlusion_at(pos);
    const float og = std::pow(10.0f, -(occ.lo_db + occ.hi_db) / 40.0f);
    audio_.play_at(clip, pos, volume * og, pitch_jitter, volume_jitter);
    Entry& e = add(Kind::Shot, audio_.clip_name(clip));
    e.natural = true;
    e.block_wait = 0.0f;
    e.s.left_s = audio_.clip_seconds(clip);
    e.s.blocked = occ.blocked; e.s.between = occ.what; e.block_wait = kBlockEveryS;
    place(e, pos, glm::vec3(0.0f), volume * og);
}

void WorldSound::play_effect(ClipID clip, glm::vec3 pos, float volume, float pitch, float delay_s, float lpf_hz, int lpf_order, float start_s, bool obstacles) {
    uint16_t between = 0; float blocked = 0.0f;
    if (obstacles) {        // (what is between: quieter, and the highs it takes gone - sound_occlusion.h)
        const sound_occl::Result occ = audio_.occlusion_at(pos);
        volume *= occ.gain;
        if (occ.cutoff_hz < 18000.0f) lpf_hz = (std::min)(lpf_hz > 0.0f && lpf_hz < 18000.0f ? lpf_hz : 18000.0f, occ.cutoff_hz);
        between = occ.what; blocked = occ.blocked;
    }
    audio_.play_effect(clip, pos, volume, pitch, delay_s, lpf_hz, lpf_order, start_s);
    Entry& e = add(Kind::Shot, audio_.clip_name(clip));
    e.s.between = between; e.s.blocked = blocked;
    e.block_wait = 0.0f;
    e.s.left_s = (std::max)(delay_s, 0.0f) + (std::max)(audio_.clip_seconds(clip) - start_s, 0.0f) / (std::max)(pitch, 0.1f);
    e.s.lowpass_hz = lpf_hz > 0.0f && lpf_hz < 18000.0f ? lpf_hz : 0.0f;
    place(e, pos, glm::vec3(0.0f), volume);
}

}  // namespace vibe
