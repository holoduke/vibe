#pragma once
// THE SERVICE STATION'S MUSIC, the part that is plain logic (2026-12-03): a record player whose samples
// are asked for on the audio thread, and the reader of the files it plays. The tunes are made by
// tools/music/make_music.py (assets/music/*.wav, mono 16 bit; playlist.txt names them); the game side -
// where the jukebox and the radio stand, how they are heard - is vk_engine/station_detail.cpp, through
// the spatialiser every placed sound goes through (audio.h "A STREAM").
//
// A RecordPlayer plays its records in turn: a record to its end, `gap` of nothing (the arm lifting, the
// next record coming down), the next; after the last the first again. skip() from the game thread: the
// record fades out in `fade` and the next begins after a short gap. One record: it loops.
// read() is for the audio thread: no lock, no allocation; the records must not change while it may run.
// Tests: tests/test_station_music.cpp.
//
// HIGH QUALITY (2026-12-10, "make high quality music in the fuel station"): the diner and the mart each loop ONE
// generated track (a stereo OGG made a seamless loop by tools/music/bar_day_track.py --for jukebox|radio; its
// playlist line names the loop: `<where> <file> <lead> <loop> <title>`). It is mixed down (mono_loop) and played
// from a ceiling speaker in the middle of its room; room_share keeps it in its room - see the constants below.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vibe::station_music {

struct Record {
    std::string file, title;
    int rate = 0;
    std::vector<int16_t> pcm;
    uint64_t lead = 0, loop = 0;      // (from the playlist line: play samples [lead, lead + loop) of the file; 0: all of it)
};

// A decoded file's loop, mixed down to one channel: frames [lead, lead + loop) of `all` (interleaved, `ch`
// channels; loop 0 = to the end). Empty when the file is shorter than its lead.
inline std::vector<int16_t> mono_loop(const std::vector<int16_t>& all, int ch, uint64_t lead, uint64_t loop) {
    std::vector<int16_t> out;
    if (ch < 1) return out;
    const uint64_t frames = all.size() / size_t(ch);
    if (lead >= frames) return out;
    const uint64_t n = loop == 0 || lead + loop > frames ? frames - lead : loop;
    out.resize(size_t(n));
    for (uint64_t i = 0; i < n; ++i) {
        int32_t sum = 0;
        for (int c = 0; c < ch; ++c) sum += all[size_t(lead + i) * size_t(ch) + size_t(c)];
        out[size_t(i)] = int16_t(sum / ch);
    }
    return out;
}

// A mono 16-bit PCM WAV file's samples. False when it is not one (or not there).
inline bool read_wav(const char* path, Record& out) {
    FILE* fp = std::fopen(path, "rb");
    if (!fp) return false;
    unsigned char h[12];
    bool ok = std::fread(h, 1, 12, fp) == 12 && std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVE", 4) == 0;
    bool fmt = false;
    while (ok) {
        unsigned char c[8];
        if (std::fread(c, 1, 8, fp) != 8) { ok = false; break; }
        const uint32_t n = uint32_t(c[4]) | uint32_t(c[5]) << 8 | uint32_t(c[6]) << 16 | uint32_t(c[7]) << 24;
        if (std::memcmp(c, "fmt ", 4) == 0) {
            unsigned char f[16];
            if (n < 16 || std::fread(f, 1, 16, fp) != 16) { ok = false; break; }
            const int format = f[0] | f[1] << 8, channels = f[2] | f[3] << 8, bits = f[14] | f[15] << 8;
            out.rate = int(uint32_t(f[4]) | uint32_t(f[5]) << 8 | uint32_t(f[6]) << 16 | uint32_t(f[7]) << 24);
            if (format != 1 || channels != 1 || bits != 16 || out.rate <= 0) { ok = false; break; }
            fmt = true;
            std::fseek(fp, long(n - 16 + (n & 1u)), SEEK_CUR);
        } else if (std::memcmp(c, "data", 4) == 0) {
            if (!fmt) { ok = false; break; }
            out.pcm.resize(n / 2);
            ok = std::fread(out.pcm.data(), 2, out.pcm.size(), fp) == out.pcm.size();       // (little-endian, as this machine)
            break;
        } else std::fseek(fp, long(n + (n & 1u)), SEEK_CUR);
    }
    std::fclose(fp);
    if (!ok) out.pcm.clear();
    return ok && !out.pcm.empty();
}

// playlist.txt: `<where> <file> <title ...>` a line; '#' begins a comment. Returns the lines of `where`
// (file and title only - the samples are read by whoever wants them).
inline std::vector<Record> read_playlist(const char* path, const char* where) {
    std::vector<Record> out;
    FILE* fp = std::fopen(path, "r");
    if (!fp) return out;
    char line[256];
    while (std::fgets(line, sizeof(line), fp)) {
        char w[32] = {}, f[96] = {}; int at = 0;
        if (line[0] == '#' || std::sscanf(line, "%31s %95s %n", w, f, &at) < 2 || std::strcmp(w, where) != 0) continue;
        Record r; r.file = f;
        unsigned long long lead = 0, loop = 0; int at2 = 0;          // (optional: the loop's samples)
        if (std::sscanf(line + at, "%llu %llu %n", &lead, &loop, &at2) == 2 && at2 > 0) { r.lead = lead; r.loop = loop; at += at2; }
        r.title = line + at;
        while (!r.title.empty() && (r.title.back() == '\n' || r.title.back() == '\r' || r.title.back() == ' ')) r.title.pop_back();
        out.push_back(std::move(r));
    }
    std::fclose(fp);
    return out;
}

// THE SAME RECORD ON EVERY MACHINE (LAN, protocol 28). What plays is told as "record `rec` began at the
// moment T of the session's clock"; where a player has to be `elapsed` samples after T follows from the
// records' lengths alone (they come from the same files everywhere): which record, how far into it, or
// how much of the gap before it is left.
struct Spot { int rec = 0; size_t pos = 0, wait = 0; };
inline Spot spot_at(const std::vector<size_t>& len, size_t gap, int rec, uint64_t elapsed) {
    Spot s;
    const size_t n = len.size();
    if (n == 0) return s;
    const size_t g = n > 1 ? gap : 0;
    uint64_t total = 0;
    for (size_t l : len) total += l + g + 1;      // (+1: the one sample of nothing in which a player finds a record at its end)
    if (total == 0) return s;
    elapsed %= total;
    size_t r = size_t(rec < 0 ? 0 : rec) % n;
    while (elapsed >= uint64_t(len[r] + g + 1)) { elapsed -= len[r] + g + 1; r = (r + 1) % n; }
    if (elapsed < len[r]) { s.rec = int(r); s.pos = size_t(elapsed); }
    else { s.rec = int((r + 1) % n); s.wait = size_t(len[r] + g + 1 - elapsed); }
    return s;
}

class RecordPlayer {
public:
    // game thread: be at that spot (the audio thread takes it at its next read)
    void seek(const Spot& s) {
        seek_pos_.store(s.pos, std::memory_order_relaxed); seek_wait_.store(s.wait, std::memory_order_relaxed);
        seek_rec_.store(s.rec, std::memory_order_release);
    }
    // gap, fade: in samples of the records' rate.
    void set(const std::vector<Record>* records, size_t gap, size_t fade) {
        recs_ = records; gap_ = gap; fade_ = fade > 0 ? fade : 1;
        cur_ = 0; pos_ = 0; wait_ = 0; fading_ = 0; seen_ = skips_.load(std::memory_order_relaxed);
        now_.store(0, std::memory_order_relaxed);
    }
    void skip() { skips_.fetch_add(1, std::memory_order_relaxed); }                 // game thread: the next record
    int  now() const { return now_.load(std::memory_order_relaxed); }               // which record plays (or is about to)
    float seconds() const { return secs_.load(std::memory_order_relaxed); }         // how far into it

    // AUDIO THREAD: n mono samples, -1..1.
    size_t read(float* out, size_t n) {
        const size_t count = recs_ ? recs_->size() : 0;
        if (count == 0) { for (size_t i = 0; i < n; ++i) out[i] = 0.0f; return n; }
        const int sr = seek_rec_.exchange(-1, std::memory_order_acquire);
        if (sr >= 0) {
            cur_ = size_t(sr) % count;
            pos_ = std::min(seek_pos_.load(std::memory_order_relaxed), (*recs_)[cur_].pcm.size());
            wait_ = seek_wait_.load(std::memory_order_relaxed);
            fading_ = 0; seen_ = skips_.load(std::memory_order_relaxed);
            now_.store(int(cur_), std::memory_order_relaxed);
        }
        const uint32_t s = skips_.load(std::memory_order_relaxed);
        if (s != seen_) { seen_ = s; if (fading_ == 0) fading_ = fade_; }
        for (size_t i = 0; i < n; ++i) {
            float v = 0.0f;
            const std::vector<int16_t>& pcm = (*recs_)[cur_].pcm;
            if (wait_ > 0) --wait_;
            else if (pos_ < pcm.size()) v = float(pcm[pos_++]) * (1.0f / 32768.0f);
            else next(count, count > 1 ? gap_ : 0);
            if (fading_ > 0) {
                v *= float(fading_) / float(fade_);
                if (--fading_ == 0) next(count, gap_ / 3);
            }
            out[i] = v;
        }
        const int rate = (*recs_)[cur_].rate;
        secs_.store(rate > 0 ? float(pos_) / float(rate) : 0.0f, std::memory_order_relaxed);
        return n;
    }

private:
    void next(size_t count, size_t wait) {
        cur_ = (cur_ + 1) % count; pos_ = 0; wait_ = wait;
        now_.store(int(cur_), std::memory_order_relaxed);
    }
    const std::vector<Record>* recs_ = nullptr;
    size_t gap_ = 0, fade_ = 1, cur_ = 0, pos_ = 0, wait_ = 0, fading_ = 0;
    uint32_t seen_ = 0;
    std::atomic<uint32_t> skips_{0};
    std::atomic<int> seek_rec_{-1};
    std::atomic<size_t> seek_pos_{0}, seek_wait_{0};
    std::atomic<int> now_{0};
    std::atomic<float> secs_{0.0f};
};

// How the two are heard (sound_space::Shape: full within ref, how bright beside it, how far at all; dB a
// metre for ground and air; where the highs are halved) and how loud they are set beside them.
//   the jukebox: fills the diner (5 m: -3 dB, the far end 18 m: -11 dB), outside it is behind the
//   building's walls (sound_occlusion.h: a source in a room the listener is not in), gone by 130 m;
//   the radio: a small set behind the shop's counter, band-limited already in its file, gone by 45 m.
constexpr float kJukeRef = 5.0f, kJukeTop = 9000.0f, kJukeHear = 130.0f, kJukeLevel = 1.15f;
constexpr float kRadioRef = 2.0f, kRadioTop = 3800.0f, kRadioHear = 45.0f, kRadioLevel = 0.45f;
constexpr float kGapS = 1.6f, kFadeS = 0.35f;      // between two records; a skipped record's fade

// THE CEILING SPEAKERS (2026-12-10): the diner's and the mart's music each from one speaker at the middle of its
// room, under the ceiling (the room: the package's `zone diner_* / shop_*` boxes together). In the room: about
// 5 dB from under the speaker to the far corner, never louder than conversation (the voices stay on top);
// set by numbers - the playlist's tracks are at -16.5 dBFS RMS.
constexpr float kSpeakerRef = 7.0f, kSpeakerTop = 12000.0f, kSpeakerHear = 60.0f;
constexpr float kDinerLevel = 0.62f, kMartLevel = 0.50f;
// room_share: what of a room's music is let through, ON TOP of the spatialiser (which takes the walls' lows and
// highs where it finds them): 1 in the room; the other room of the building (one wall away: the spatialiser
// sees both as one room under one roof) kOtherRoom; outside kAtWall at the wall, fading to nothing kOutsideM
// from it - so a few metres out of the door it is a murmur, at the pumps nothing. Margins: a doorway's step.
constexpr float kOtherRoom = 0.10f, kAtWall = 0.35f, kOutsideM = 10.0f;
inline float room_share(const float ear[3], const float lo[3], const float hi[3], const float other_lo[3], const float other_hi[3]) {
    auto inside = [&](const float* a, const float* b) {
        for (int k = 0; k < 3; ++k) if (ear[k] < a[k] - 0.2f || ear[k] > b[k] + 0.2f) return false;
        return true;
    };
    if (inside(lo, hi)) return 1.0f;
    if (inside(other_lo, other_hi)) return kOtherRoom;
    float d2 = 0.0f;
    for (int k = 0; k < 3; ++k) { const float e = ear[k] < lo[k] ? lo[k] - ear[k] : ear[k] > hi[k] ? ear[k] - hi[k] : 0.0f; d2 += e * e; }
    const float t = std::min(std::sqrt(d2) / kOutsideM, 1.0f);
    const float s = 1.0f - t * t * (3.0f - 2.0f * t);
    return kAtWall * s;
}

}  // namespace vibe::station_music
