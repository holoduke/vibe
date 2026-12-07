// vibe_jetsound: renders jets OFFLINE through the game's own sound chain and measures them
// (2026-12-07). The owner cannot be asked to listen to every change and an agent cannot listen
// at all: this writes WAVs to listen to and prints the numbers the sound is set by.
//
//   vibe_jetsound <out dir> [<assets/sounds dir>]
//
// What it runs, per 1/60 s frame, as pilot.cpp pilot_audio_tick does: the spool (jet_roar::spool_step),
// the jet's track and where its sound left from (jet_roar::Track), the roar share, the level
// (layer_level x level_factor x the knee), and per sample the synthesiser (jet_synth.h) and the
// recordings' roar (jet_roar.h RoarStream, from assets/sounds/jet_flyby_*.mp3 when found) through
// the spatialiser's own curves and DSP (sound_space.h gain / cutoff / Doppler / ears,
// sound_dsp.h SpatialVoice), the Doppler as a pitch (as ma_sound_set_pitch does). Not in it: the
// reverb (an open field sends ~4 %), occlusion (open ground), the rest of the mix and its duck,
// the output limiter.
//
// Writes jetsound_flyby_300m.wav, jetsound_idle_{100,500,1000}m.wav, jetsound_runup_150m.wav,
// jetsound_walkaround_60m.wav (48 kHz stereo 16 bit) and prints: the gain table, each layer's
// share by power and direction, octave-band spectra of the renders.
#define _CRT_SECURE_NO_WARNINGS
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DEVICE_IO
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#include "miniaudio.h"

#include "engine/jet_roar.h"
#include "engine/jet_synth.h"
#include "engine/sound_dsp.h"
#include "engine/sound_space.h"

#include <glm/glm.hpp>

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace vibe;
namespace jr = vibe::jet_roar;
namespace ss = vibe::sound_space;

namespace {

constexpr int kOutRate = 48000;
constexpr float kFrameDt = 1.0f / 60.0f;
// (pilot.cpp's shapes)
constexpr ss::Shape kJetShape{ jr::kRef, 11000.0f, 3000.0f, jr::kAirDbPerM, 100.0f };
constexpr float kRiseS = 0.10f, kFallS = 0.25f, kDopplerS = 0.15f;      // (audio.cpp)
float follow(float dt, float tau) { return 1.0f - std::exp(-dt / tau); }
double dbfs(double rms) { return rms > 1.0e-9 ? 20.0 * std::log10(rms) : -180.0; }

// A mono source pulled at a rate (its own rate -> 48 kHz x the Doppler), linear interpolation.
struct Pull {
    std::function<void(float*, size_t)> read;
    float src_rate = 44100.0f;
    std::vector<float> buf = std::vector<float>(512);
    size_t n = 0, at = 0;
    double frac = 0.0;
    float a = 0.0f, b = 0.0f;
    bool primed = false;
    float next() {
        if (at >= n) { read(buf.data(), buf.size()); n = buf.size(); at = 0; }
        return buf[at++];
    }
    float sample(float pitch) {
        if (!primed) { a = next(); b = next(); primed = true; }
        const float y = a + (b - a) * float(frac);
        frac += double(src_rate / float(kOutRate) * pitch);
        while (frac >= 1.0) { frac -= 1.0; a = b; b = next(); }
        return y;
    }
};

// One spatialised voice as audio.cpp spatial_update + SpatialVoice has it.
struct Voice {
    ss::Shape shape;
    sound_dsp::SpatialVoice dsp;
    Pull pull;
    float heard = 0.0f, doppler = 1.0f; bool fresh = true;
    float hz = 0.0f, dist = 0.0f;
    void prepare() { dsp.prepare(float(kOutRate)); }
    // the frame's update: the source at pos with vel, `level`; the listener at ear looking along front
    void update(glm::vec3 pos, glm::vec3 vel, float level, glm::vec3 ear, glm::vec3 front, float dt, float ridden_hz = 0.0f) {
        const glm::vec3 right = glm::normalize(glm::cross(front, glm::vec3(0, 1, 0)));
        const glm::vec3 to = ear - pos;
        const float d = glm::length(to);
        const glm::vec3 nrm = d > 1.0e-3f ? to / d : glm::vec3(0, 0, 1);
        float g, h, dop = 1.0f;
        ss::Ears e;
        if (ridden_hz > 0.0f) { g = level; h = ridden_hz; }
        else {
            e = ss::ears(glm::dot(-nrm, right), glm::dot(-nrm, front), d);
            g = level * ss::gain(d, shape);
            h = ss::cutoff_hz(d, shape.top_hz, shape.air_half_m) * (1.0f - ss::kRearDull * e.rear);
            dop = ss::doppler(glm::dot(vel, nrm), 0.0f, d);
        }
        h = std::clamp(h, 150.0f, 20000.0f);
        if (fresh) { doppler = dop; heard = g; fresh = false; }
        doppler += (dop - doppler) * follow(dt, kDopplerS);
        heard += (g - heard) * follow(dt, g > heard ? kRiseS : kFallS);
        using P = sound_dsp::SpatialVoice;
        const float sr = float(kOutRate);
        dsp.set(P::GainL, heard * e.gain_l * 1.41421356f);
        dsp.set(P::GainR, heard * e.gain_r * 1.41421356f);
        dsp.set(P::Lowpass, sound_dsp::onepole((std::min)(h * 1.554f, 0.45f * sr), sr));
        dsp.set(P::ShadowL, e.shadow_l); dsp.set(P::ShadowR, e.shadow_r);
        dsp.set(P::DelayL, e.delay_l_s * sr); dsp.set(P::DelayR, e.delay_r_s * sr);
        dsp.set(P::Send, 0.0f);
        hz = h; dist = d;
    }
    // n frames of the voice added into stereo `out`
    void render(float* out, int n) {
        std::vector<float> mono(static_cast<size_t>(n)), dry(static_cast<size_t>(n) * 2), send(static_cast<size_t>(n) * 2);
        for (int i = 0; i < n; ++i) mono[size_t(i)] = pull.sample(doppler);
        dsp.process(mono.data(), 1, dry.data(), 2, send.data(), 2, n);
        for (int i = 0; i < 2 * n; ++i) out[i] += dry[size_t(i)];
    }
};

// A jet, as pilot_audio_tick has it.
struct Jet {
    JetSynth syn{ 7u };
    std::unique_ptr<jr::RoarStream> roar;
    Voice eng, rv;
    jr::Track track;
    double clock = 0.0;
    float n1 = jr::kIdleN1, ab = 0.0f, share = -1.0f, fade = 0.0f;
    // the frame's numbers (for the log)
    float d = 0.0f, agl = 0.0f, heard_db = -120.0f, eng_level = 0.0f, roar_level = 0.0f, aim = 0.0f, tau = 0.0f;
    explicit Jet(const std::vector<float>* loop) {
        eng.shape = kJetShape; eng.prepare();
        eng.pull.read = [this](float* o, size_t k) { syn.read(o, k); };
        eng.pull.src_rate = float(JetSynth::kRate);
        rv.shape = jr::kRoarShape; rv.prepare();
        if (loop && !loop->empty()) {
            roar = std::make_unique<jr::RoarStream>(loop, 3u);
            rv.pull.read = [this](float* o, size_t k) { roar->read(o, k); };
            rv.pull.src_rate = float(jr::RoarStream::kRate);
        } else rv.pull.read = [](float* o, size_t k) { for (size_t i = 0; i < k; ++i) o[i] = 0.0f; };
    }
    // thr: throttle 0..1, or < 0 shut down
    void frame(glm::vec3 pos, glm::vec3 vel, glm::vec3 fwd, float thr, float burner, glm::vec3 ear, glm::vec3 front, float ear_agl, float dt) {
        clock += double(dt);
        n1 = jr::spool_step(n1, thr < 0.0f ? 0.0f : jr::n1_for_throttle(thr), dt);
        ab += std::clamp(burner - ab, -dt * 0.5f, dt * 2.5f);
        track.push(clock, pos, vel);
        glm::vec3 p = pos, v = vel;
        if (!track.heard(clock, ear, p, v, tau)) { p = pos; v = vel; tau = 0.0f; }
        agl = p.y;                                           // (flat ground at y = 0)
        d = glm::distance(p, ear);
        const float want = roar ? jr::roar_share(agl, d) : 0.0f;
        share = share < 0.0f ? want : share + (want - share) * (1.0f - std::exp(-dt / jr::kFollowS));
        aim = glm::dot(glm::normalize(fwd), glm::normalize(ear - p));
        const float adb = jet_layers::aim_db(n1, ab, aim);
        heard_db = jr::heard_dbfs(d, n1, ab, agl, ear_agl) + adb;
        const float knee = jr::group_knee(heard_db);
        const float lf = jr::level_factor(d, n1, ab, agl, ear_agl, adb);
        const jr::Mix m = jr::mix_of(share);
        syn.want.store(n1); syn.burner.store(ab); syn.aim.store(aim);
        eng_level = jr::layer_level(jr::kSynthRms) * knee * lf * m.synth;
        eng.update(p - glm::normalize(fwd) * 4.0f, v, eng_level, ear, front, dt);
        fade = std::clamp(fade + (share > 0.02f ? dt : -dt) / jr::kFadeInS, 0.0f, 1.0f);
        if (roar) {
            roar->refl_s.store(jr::reflect_delay_s(glm::length(glm::vec2(p.x - ear.x, p.z - ear.z)), p.y, ear_agl));
            roar->refl_g.store(jr::reflect_gain(ear_agl));
            roar->turb.store(jr::smooth01((d - 500.0f) / 2500.0f));
        }
        roar_level = jr::layer_level(jr::kRoarRms) * knee * lf * m.roar * fade;
        rv.update(p, v, roar_level, ear, front, dt);
    }
    void render(float* out, int n) { eng.render(out, n); if (roar_level > 0.0f || rv.heard > 1.0e-6f) rv.render(out, n); }
};

bool write_wav(const std::string& path, const std::vector<float>& st) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t frames = uint32_t(st.size() / 2), data = frames * 4;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32(kOutRate); u32(kOutRate * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(data);
    std::vector<int16_t> s(st.size());
    for (size_t i = 0; i < st.size(); ++i) s[i] = int16_t(std::lround(std::clamp(st[i], -1.0f, 1.0f) * 32767.0f));
    std::fwrite(s.data(), 2, s.size(), f);
    std::fclose(f);
    return true;
}

// Octave bands (63 Hz .. 16 kHz) of a stretch of the left+right mix: Welch, 8192-point Hann.
void fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -6.2831853f / float(len);
        const std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) { std::complex<float> w(1.0f); for (size_t j = 0; j < len / 2; ++j) { const auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; } }
    }
}
constexpr float kBands[9] = { 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
std::string bands(const std::vector<float>& st, double t0, double t1) {
    const size_t N = 8192;
    size_t a = size_t(std::max(0.0, t0) * kOutRate), b = std::min(st.size() / 2, size_t(t1 * kOutRate));
    double pw[9] = {}; int segs = 0; double total = 0.0;
    for (size_t s = a; s + N <= b; s += N / 2, ++segs) {
        std::vector<std::complex<float>> x(N);
        for (size_t i = 0; i < N; ++i) { const float w = 0.5f - 0.5f * std::cos(6.2831853f * float(i) / float(N)); x[i] = 0.5f * (st[2 * (s + i)] + st[2 * (s + i) + 1]) * w; }
        fft(x);
        for (size_t k = 1; k < N / 2; ++k) {
            const float hz = float(k) * kOutRate / float(N), p = std::norm(x[k]);
            total += p;
            for (int i = 0; i < 9; ++i) if (hz >= kBands[i] / 1.41421356f && hz < kBands[i] * 1.41421356f) pw[i] += p;
        }
    }
    double rms = 0.0; { size_t c = 0; for (size_t i = a; i < b; ++i, ++c) rms += 0.5 * (double(st[2 * i]) * st[2 * i] + double(st[2 * i + 1]) * st[2 * i + 1]); rms = std::sqrt(rms / double(std::max<size_t>(c, 1))); }
    char buf[512]; int o = std::snprintf(buf, sizeof buf, "%5.1f-%5.1f s  RMS %6.1f dBFS | bands (dB of the whole):", t0, t1, dbfs(rms));
    for (int i = 0; i < 9; ++i) o += std::snprintf(buf + o, sizeof buf - size_t(o), " %s%.0f", i ? "" : "", total > 0 && pw[i] > 0 ? 10.0 * std::log10(pw[i] / total) : -99.0);
    return buf;
}
std::string band_head() {
    std::string s = "                                           ";
    char b[16]; for (float f : kBands) { std::snprintf(b, sizeof b, " %s", f >= 1000 ? (std::to_string(int(f / 1000)) + "k").c_str() : std::to_string(int(f)).c_str()); s += b; }
    return s;
}

// A spectrogram as a picture (PPM): time across, 30 Hz .. 20 kHz up on a log scale, 70 dB of range.
bool spectrogram(const std::string& path, const std::vector<float>& st) {
    const size_t N = 4096, hop = 1200, frames = st.size() / 2;
    const int W = int(frames > N ? (frames - N) / hop : 0), H = 300;
    if (W <= 0) return false;
    std::vector<float> img(size_t(W) * H, -200.0f);
    float top = -200.0f;
    for (int c = 0; c < W; ++c) {
        std::vector<std::complex<float>> x(N);
        for (size_t i = 0; i < N; ++i) { const size_t s = size_t(c) * hop + i; const float w = 0.5f - 0.5f * std::cos(6.2831853f * float(i) / float(N)); x[i] = 0.5f * (st[2 * s] + st[2 * s + 1]) * w; }
        fft(x);
        for (int r = 0; r < H; ++r) {
            const float f0 = 30.0f * std::pow(20000.0f / 30.0f, float(r) / H), f1 = 30.0f * std::pow(20000.0f / 30.0f, float(r + 1) / H);
            const size_t k0 = std::max<size_t>(1, size_t(f0 * N / kOutRate)), k1 = std::max(k0 + 1, size_t(f1 * N / kOutRate));
            float p = 0.0f; for (size_t k = k0; k < k1 && k < N / 2; ++k) p = std::max(p, std::norm(x[k]));
            const float db = 10.0f * std::log10(p + 1e-20f);
            img[size_t(H - 1 - r) * W + size_t(c)] = db; top = std::max(top, db);
        }
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (float db : img) {
        const float t = std::clamp((db - (top - 70.0f)) / 70.0f, 0.0f, 1.0f);
        const unsigned char px[3] = { (unsigned char)(255 * std::min(1.0f, t * 2.0f)), (unsigned char)(255 * std::clamp(t * 2.0f - 0.6f, 0.0f, 1.0f)), (unsigned char)(255 * std::clamp(t * 3.0f - 2.0f, 0.0f, 1.0f) + 60 * (1.0f - t) * (t > 0.0f)) };
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
    return true;
}

std::vector<float> decode(const std::string& path) {
    std::vector<float> out;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, ma_uint32(jr::RoarStream::kRate));
    ma_decoder dec;
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS) return out;
    float buf[4096]; ma_uint64 got = 0;
    while (ma_decoder_read_pcm_frames(&dec, buf, 4096, &got) == MA_SUCCESS && got > 0) out.insert(out.end(), buf, buf + got);
    ma_decoder_uninit(&dec);
    return out;
}

// A scene: per frame the jet's pose and power and the listener; rendered for `secs`.
struct Pose { glm::vec3 pos, vel, fwd; float thr, ab; glm::vec3 ear, front; };
std::vector<float> run(const char* name, float secs, const std::vector<float>* loop, float n1_start, const std::function<Pose(float)>& at, float log_every = 1.0f) {
    Jet J(loop);
    J.n1 = n1_start;
    const int per = kOutRate / 60;
    const int frames = int(secs * 60.0f);
    std::vector<float> st(size_t(frames) * size_t(per) * 2, 0.0f);
    std::printf("\n== %s ==\n   t s   dist m  agl m  aim   N1   ab   heard dBFS  roar share  ENGINE level -> heard / OUT dBFS   ROAR level -> heard   low-pass Hz  Doppler\n", name);
    float next_log = 0.0f;
    for (int fr = 0; fr < frames; ++fr) {
        const float t = float(fr) * kFrameDt;
        const Pose P = at(t);
        J.frame(P.pos, P.vel, P.fwd, P.thr, P.ab, P.ear, P.front, P.ear.y, kFrameDt);
        J.render(st.data() + size_t(fr) * size_t(per) * 2, per);
        if (t >= next_log) {
            next_log += log_every;
            std::printf("%6.1f %8.0f %6.0f %5.2f %4.2f %4.2f %9.1f %9.2f    %10.5f -> %.5f / %6.1f   %10.5f -> %.5f   %8.0f  %6.3f\n",
                        double(t), double(J.d), double(J.agl), double(J.aim), double(J.n1), double(J.ab), double(J.heard_db), double(std::max(J.share, 0.0f)),
                        double(J.eng_level), double(J.eng.heard), dbfs(J.eng.dsp.out_rms()), double(J.roar_level), double(J.rv.heard), double(J.eng.hz), double(J.eng.doppler));
        }
    }
    return st;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    const std::string snd = argc > 2 ? argv[2] : "assets/sounds";
    // the recordings' roar loop, as the game makes it (pilot.cpp)
    std::vector<std::vector<float>> clips;
    for (int i = 1; i <= 3; ++i) { auto c = decode(snd + "/jet_flyby_" + std::to_string(i) + ".mp3"); if (!c.empty()) clips.push_back(std::move(c)); }
    jr::RoarLoopInfo info;
    std::vector<float> loop = clips.size() == 3 ? jr::build_roar_loop(clips, { 3.70f, 6.60f, 3.50f }, jr::RoarStream::kRate, &info) : std::vector<float>{};
    std::printf("roar loop: %d parts, %.1f s, rms %.3f%s\n", info.parts, double(info.seconds), double(info.rms), loop.empty() ? "  (NOT FOUND: the renders have the synthesised engine only)" : "");

    // --- THE GAIN TABLE ---
    std::printf("\nHEARD dBFS (RMS an ear, before the knee; '-' = cut) - the wind beside the listener is about -34\n");
    struct Case { const char* name; float n1, ab, agl; };
    const Case cases[] = { { "ground, idle (N1 .22)", 0.22f, 0.0f, 2.0f }, { "ground, taxi (N1 .40)", 0.40f, 0.0f, 2.0f },
                           { "ground, full + burner", 1.0f, 1.0f, 2.0f }, { "air 300 m, patrol (.80)", 0.80f, 0.0f, 300.0f },
                           { "air 300 m, full + burner", 1.0f, 1.0f, 300.0f }, { "air 60 m, idle (.22)", 0.22f, 0.0f, 60.0f } };
    const float ds[] = { 50, 100, 200, 300, 500, 600, 800, 1000, 1500, 2000, 3000, 5000, 8000 };
    std::printf("%-26s", "distance m"); for (float d : ds) std::printf("%7.0f", double(d)); std::printf("\n");
    for (const Case& c : cases) {
        std::printf("%-26s", c.name);
        for (float d : ds) {
            const float h = jr::heard_dbfs(d, c.n1, c.ab, c.agl, 1.7f), a = jr::audible(h);
            if (a <= 0.0f) std::printf("%7s", "-"); else std::printf("%7.1f", double(h + 20.0f * std::log10(a)));
        }
        std::printf("\n");
    }
    std::printf("(old rule, every case: the air curve at patrol power:"); for (float d : ds) std::printf(" %.0f", double(jr::target_dbfs(d))); std::printf(")\n");

    // --- THE LAYERS: each one's RMS out of the synthesiser (dB of kOut) by power and direction ---
    std::printf("\nLAYERS (dB against the output's side-on RMS %.3f; '.' under -40)\n%-30s", double(JetSynth::kOut), "N1 ab  dir      total");
    for (int k = 0; k < jet_layers::kCount; ++k) std::printf("%9s", jet_layers::kName[k]);
    std::printf("\n");
    for (float n1 : { 0.22f, 0.5f, 0.8f, 1.0f })
        for (float ab : { 0.0f, 1.0f }) {
            if (ab > 0.0f && n1 < 1.0f) continue;
            for (float aim : { 1.0f, 0.0f, -0.766f }) {
                JetSynth s(1u);
                s.want = n1; s.burner = ab; s.aim = aim;
                std::vector<float> buf(44100);
                for (int r = 0; r < 4; ++r) s.read(buf.data(), buf.size());        // (settled)
                double e = 0.0; float lr[jet_layers::kCount];
                std::vector<float> b2(44100 * 2); s.read(b2.data(), b2.size());
                for (int k = 0; k < jet_layers::kCount; ++k) lr[k] = s.layer_rms[k].load();
                float pk = 0.0f; for (float x : b2) { e += double(x) * x; pk = std::max(pk, std::abs(x)); }
                const double tot = std::sqrt(e / double(b2.size()));
                std::printf("%4.2f %3.0f %-10s %6.1f  pk%5.1f ", double(n1), double(ab), aim > 0.5f ? "front" : aim > -0.5f ? "side" : "rear 140", dbfs(tot / JetSynth::kOut), dbfs(double(pk) / tot));
                for (int k = 0; k < jet_layers::kCount; ++k) { const double db = dbfs(double(lr[k]) / JetSynth::kOut); if (db < -40.0) std::printf("%9s", "."); else std::printf("%9.1f", db); }
                std::printf("\n");
            }
        }
    {   // what the engine puts out at the meter near it (side on, patrol power, the low-pass at 30 m): kSynthRms
        JetSynth s(1u); s.want = 0.8f; s.aim = 0.0f;
        std::vector<float> buf(44100 * 4); s.read(buf.data(), buf.size());
        const float a = sound_dsp::onepole(ss::cutoff_hz(30.0f, kJetShape.top_hz, kJetShape.air_half_m) * 1.554f, 44100.0f);
        float l1 = 0, l2 = 0; double e = 0; size_t c = 0;
        for (size_t i = 0; i < buf.size(); ++i) { l1 += a * (buf[i] - l1); l2 += a * (l1 - l2); if (i > 44100) { e += double(l2) * l2; ++c; } }
        std::printf("\nthe engine at the meter (patrol, side on, through the low-pass at 30 m): RMS %.4f (jet_roar.h kSynthRms = %.4f)\n", std::sqrt(e / double(c)), double(jr::kSynthRms));
    }

    const std::vector<float>* L = loop.empty() ? nullptr : &loop;
    const glm::vec3 north(0, 0, -1);
    std::vector<std::pair<std::string, std::vector<float>>> out;
    // 1. A FLY-BY AT 300 m: 120 m up, 275 m to the side (300 m at the closest), 200 m/s, patrol power;
    //    the listener stands, looking at its line. Overhead at t = 20 s.
    out.push_back({ "jetsound_flyby_300m.wav", run("fly-by at 300 m (120 m up, 275 m off, 200 m/s, patrol power)", 40.0f, L, 0.8f, [&](float t) {
        const glm::vec3 v(200.0f, 0, 0);
        return Pose{ glm::vec3(-4000.0f + 200.0f * t, 120.0f, -275.0f), v, glm::vec3(1, 0, 0), 0.75f, 0.0f, glm::vec3(0, 1.7f, 0), north }; }) });
    // 2. AN IDLING JET ON THE GROUND, side on, from 100 / 500 / 1000 m (8 s each)
    for (float dist : { 100.0f, 500.0f, 1000.0f }) {
        const std::string nm = "jetsound_idle_" + std::to_string(int(dist)) + "m.wav";
        out.push_back({ nm, run(("idling on the ground, side on, " + std::to_string(int(dist)) + " m").c_str(), 8.0f, L, jr::kIdleN1, [&](float) {
            return Pose{ glm::vec3(0, 2.0f, -dist), glm::vec3(0), glm::vec3(1, 0, 0), 0.0f, 0.0f, glm::vec3(0, 1.7f, 0), north }; }, 2.0f) });
    }
    // 3. A RUN-UP ON THE GROUND from 150 m, the listener 140 deg off the nose (the exhaust's side):
    //    idle 4 s, full power 6 s, afterburner 6 s, back to idle 6 s, shut down 10 s
    out.push_back({ "jetsound_runup_150m.wav", run("run-up on the ground, 150 m, 140 deg off the nose", 32.0f, L, jr::kIdleN1, [&](float t) {
        const float a = 140.0f / 57.2957795f;
        const glm::vec3 fwd(std::cos(a), 0, std::sin(a));        // (the listener at +x from it, 140 deg off its nose)
        const float thr = t < 4 ? 0.0f : t < 16 ? 1.0f : t < 22 ? 0.0f : -1.0f, ab = t >= 10 && t < 16 ? 1.0f : 0.0f;
        return Pose{ glm::vec3(-150.0f, 2.0f, 0), glm::vec3(0), fwd, thr, ab, glm::vec3(0, 1.7f, 0), glm::vec3(-1, 0, 0) }; }) });
    // 4. ROUND A JET at 70 % power, 60 m from it: from the nose round the side to the tail and back (24 s)
    out.push_back({ "jetsound_walkaround_60m.wav", run("round a jet at 70 % power, 60 m: nose -> tail -> nose", 24.0f, L, jr::n1_for_throttle(0.7f), [&](float t) {
        const float a = 3.14159265f * (t < 12 ? t / 12.0f : 2.0f - t / 12.0f);       // angle from the nose
        const glm::vec3 ear(60.0f * std::cos(a), 1.7f, 60.0f * std::sin(a));
        return Pose{ glm::vec3(0, 2.0f, 0), glm::vec3(0), glm::vec3(1, 0, 0), 0.7f, 0.0f, ear, glm::normalize(glm::vec3(-ear.x, 0, -ear.z)) }; }) });

    std::printf("\nSPECTRA (octave bands, dB of the stretch's whole energy)\n%s\n", band_head().c_str());
    for (auto& [nm, st] : out) {
        if (!write_wav(dir + "/" + nm, st)) { std::printf("could not write %s/%s\n", dir.c_str(), nm.c_str()); return 1; }
        spectrogram(dir + "/" + nm.substr(0, nm.size() - 4) + "_spectrogram.ppm", st);
        float peak = 0; for (float x : st) peak = std::max(peak, std::abs(x));
        std::printf("%s  (peak %.1f dBFS)\n", nm.c_str(), dbfs(peak));
        const double len = double(st.size() / 2) / kOutRate;
        if (nm.find("flyby") != std::string::npos) for (double t : { 8.0, 15.0, 19.0, 22.0, 26.0, 33.0 }) std::printf("  %s\n", bands(st, t, t + 2.0).c_str());
        else if (nm.find("runup") != std::string::npos) for (double t : { 1.0, 7.5, 12.5, 18.5, 30.0 }) std::printf("  %s\n", bands(st, t, t + 2.0).c_str());
        else if (nm.find("walk") != std::string::npos) for (double t : { 0.2, 5.0, 8.5, 11.0 }) std::printf("  %s\n", bands(st, t, t + 1.0).c_str());
        else std::printf("  %s\n", bands(st, 1.0, len).c_str());
    }
    return 0;
}
