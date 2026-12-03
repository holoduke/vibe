#pragma once
// The loading screen's arithmetic (no Vulkan, no engine headers; tests/test_load_progress.cpp).
// The screen itself is vk_engine/loader_screen.cpp; docs/ARCHITECTURE.md "The loading screen".
//
//   STAGES     start-up is a fixed list of stages, each with a weight = the seconds it took
//              when it was measured. The bar's range is split by those weights, so the bar's
//              speed is about even over the whole start. After a start from a filled shader
//              cache the real seconds are written to a small file and are the next start's
//              weights (parse_times / format_times): the bar fits the machine it runs on.
//   TARGET     inside a stage the target creeps toward the stage's end by the time spent in it
//              (it never gets there before the stage is over), or follows a counted share
//              (set_share: 124 of 380). It only ever goes up.
//   SHOWN      what is drawn follows the target with an exponential ease, so a stage that ends
//              at once does not make the bar jump. It only ever goes up too, and is never ahead
//              of the target.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace vibe::load_progress {

struct Stage {
    const char* id;        // one word, for the times file and the log
    const char* words;     // what the player reads
    float seconds;         // measured duration: the weight
};

inline float smoothstep01(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}
inline float ease_out_cubic(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    const float k = 1.0f - x;
    return 1.0f - k * k * k;
}

// The share of a stage's range reached after `t` seconds in a stage expected to take `expected`:
// 0 at 0, 63 % of kCreepMost at the expected time, never more than kCreepMost.
inline constexpr float kCreepMost = 0.94f;
inline float creep(double t, double expected) {
    if (t <= 0.0) return 0.0f;
    const double e = std::max(expected, 0.05);
    return kCreepMost * float(1.0 - std::exp(-t / e));
}

class Tracker {
public:
    Tracker() = default;
    Tracker(const Stage* stages, int count) { reset(stages, count); }

    void reset(const Stage* stages, int count) {
        stages_.assign(stages, stages + std::max(count, 0));
        seconds_.clear();
        for (const Stage& s : stages_) seconds_.push_back(std::max(s.seconds, 0.0f));
        measured_.assign(stages_.size(), -1.0);
        layout();
        stage_ = -1; share_ = -1.0f; target_ = 0.0f; shown_ = 0.0f; done_ = false;
        stage_t0_ = 0.0; last_ = -1.0;
    }
    // Other weights (the last start's times). Taken only as a whole: one value per stage, none
    // negative, a positive sum. Before the first begin().
    bool set_seconds(const std::vector<float>& s) {
        if (s.size() != stages_.size() || stage_ >= 0) return false;
        float sum = 0.0f;
        for (float v : s) { if (!(v >= 0.0f)) return false; sum += v; }
        if (!(sum > 0.0f)) return false;
        seconds_ = s;
        layout();
        return true;
    }

    int   count() const { return int(stages_.size()); }
    int   stage() const { return stage_; }
    bool  done() const { return done_; }
    const Stage* info(int i) const { return i >= 0 && i < count() ? &stages_[size_t(i)] : nullptr; }
    float begin_of(int i) const { return i <= 0 ? 0.0f : (i >= count() ? 1.0f : edge_[size_t(i)]); }
    float end_of(int i) const { return i < 0 ? 0.0f : (i + 1 >= count() ? 1.0f : edge_[size_t(i) + 1]); }
    float expected(int i) const { return i >= 0 && i < count() ? seconds_[size_t(i)] : 0.0f; }
    // Seconds stage i really took in this start (-1: not finished).
    double measured(int i) const { return i >= 0 && i < count() ? measured_[size_t(i)] : -1.0; }

    // Stage i starts now. Stages only go forward: an earlier or the same one is ignored.
    void begin(int i, double now) {
        if (done_ || i <= stage_ || i >= count()) return;
        close(now);
        for (int k = stage_ + 1; k < i; ++k) measured_[size_t(k)] = 0.0;      // (skipped)
        stage_ = i; stage_t0_ = now; share_ = -1.0f;
        target_ = std::max(target_, begin_of(i));
    }
    // A counted share of the current stage (0..1). It only goes up.
    void set_share(float f) {
        if (stage_ < 0 || done_) return;
        share_ = std::max(share_, std::clamp(f, 0.0f, 1.0f));
    }
    void finish(double now) {
        if (done_) return;
        close(now);
        for (int k = stage_ + 1; k < count(); ++k) measured_[size_t(k)] = 0.0;
        done_ = true; target_ = 1.0f;
    }

    float target() const { return target_; }
    float shown() const { return shown_; }

    // Call once a drawn frame: moves the target and the shown value, returns the shown value.
    float advance(double now) {
        if (!done_ && stage_ >= 0) {
            const float a = begin_of(stage_), b = end_of(stage_);
            // (a counted share stops just short of the end as well: the stage ends when it says so)
            const float f = share_ >= 0.0f ? std::max(share_ * kCreepMost, creep(now - stage_t0_, expected(stage_)) * 0.25f)
                                           : creep(now - stage_t0_, expected(stage_));
            target_ = std::max(target_, a + (b - a) * f);
        }
        const double dt = last_ < 0.0 ? 0.0 : std::clamp(now - last_, 0.0, 0.05);      // (after a time without frames the bar does not leap: it walks)
        last_ = now;
        // (after the end the bar closes quickly: the game is waiting behind it)
        const double tau = done_ ? 0.10 : 0.22;
        const float k = float(1.0 - std::exp(-dt / tau));
        shown_ = std::clamp(shown_ + (target_ - shown_) * k, shown_, target_);
        if (done_ && target_ - shown_ < 0.002f) shown_ = target_;
        return shown_;
    }

private:
    void close(double now) {
        if (stage_ >= 0 && measured_[size_t(stage_)] < 0.0) measured_[size_t(stage_)] = std::max(now - stage_t0_, 0.0);
    }
    void layout() {
        const size_t n = stages_.size();
        edge_.assign(n + 1, 0.0f);
        double sum = 0.0;
        for (float s : seconds_) sum += s;
        double acc = 0.0;
        for (size_t i = 0; i < n; ++i) {
            // (no weights at all: equal shares)
            acc += sum > 0.0 ? seconds_[i] / sum : 1.0 / double(n);
            edge_[i + 1] = float(std::min(acc, 1.0));
        }
        if (n) edge_[n] = 1.0f;
    }

    std::vector<Stage>  stages_;
    std::vector<float>  seconds_;
    std::vector<float>  edge_;        // edge_[i] .. edge_[i + 1] is stage i's part of the bar
    std::vector<double> measured_;
    int    stage_ = -1;
    float  share_ = -1.0f;
    float  target_ = 0.0f, shown_ = 0.0f;
    bool   done_ = false;
    double stage_t0_ = 0.0, last_ = -1.0;
};

// ---- the times file: "<id> <seconds>" a line, and "pipelines <count>" ----
struct Times {
    std::vector<float> seconds;     // one per stage, -1 where the file has none
    int pipelines = 0;              // graphics pipelines built during the start
    bool complete() const {
        if (seconds.empty()) return false;
        for (float v : seconds) if (v < 0.0f) return false;
        return true;
    }
};
inline Times parse_times(const std::string& text, const Stage* stages, int count) {
    Times t;
    t.seconds.assign(size_t(std::max(count, 0)), -1.0f);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        const std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        char id[48] = {};
        double v = 0.0;
        if (std::sscanf(line.c_str(), "%47s %lf", id, &v) != 2) continue;
        if (!(v >= 0.0) || v > 3600.0) continue;
        if (std::string(id) == "pipelines") { t.pipelines = int(v); continue; }
        for (int i = 0; i < count; ++i)
            if (std::string(id) == stages[i].id) t.seconds[size_t(i)] = float(v);
    }
    return t;
}
inline std::string format_times(const Tracker& tr, int pipelines) {
    std::string out;
    char b[96];
    for (int i = 0; i < tr.count(); ++i) {
        std::snprintf(b, sizeof(b), "%s %.3f\n", tr.info(i)->id, std::max(tr.measured(i), 0.0));
        out += b;
    }
    std::snprintf(b, sizeof(b), "pipelines %d\n", pipelines);
    out += b;
    return out;
}

// ---- the tips: one at a time, `period` seconds each, faded in and out ----
inline int tip_index(double seconds, int count, double period, int first = 0) {
    if (count <= 0 || period <= 0.0) return 0;
    const long long n = (long long)std::floor(std::max(seconds, 0.0) / period);
    return int((n + first) % count);
}
inline float tip_alpha(double seconds, double period, double fade = 0.35) {
    if (period <= 0.0) return 1.0f;
    const double t = std::fmod(std::max(seconds, 0.0), period);
    const double a = std::min(t, period - t) / std::max(fade, 1e-3);
    return smoothstep01(float(a));
}

// ---- the picture: the rectangle of the image that covers a screen of another shape ----
// u0, v0, u1, v1 of a w_img x h_img picture drawn over the whole of a w_scr x h_scr screen,
// nothing stretched (the longer side is cut, centred), then enlarged by `zoom` (>= 1) and
// moved by pan_x, pan_y (-1 .. 1: as far as the zoom leaves room).
struct Cover { float u0, v0, u1, v1; };
inline Cover cover_fit(float w_img, float h_img, float w_scr, float h_scr, float zoom = 1.0f, float pan_x = 0.0f, float pan_y = 0.0f) {
    Cover c{ 0.0f, 0.0f, 1.0f, 1.0f };
    if (!(w_img > 0.0f && h_img > 0.0f && w_scr > 0.0f && h_scr > 0.0f)) return c;
    const float a_img = w_img / h_img, a_scr = w_scr / h_scr;
    float su = 1.0f, sv = 1.0f;                  // the share of the picture that is seen
    if (a_scr > a_img) sv = a_img / a_scr; else su = a_scr / a_img;
    zoom = std::max(zoom, 1.0f);
    su /= zoom; sv /= zoom;
    const float room_u = (1.0f - su) * 0.5f, room_v = (1.0f - sv) * 0.5f;
    // (a cut for the screen's shape stays centred: the pan uses only the zoom's room)
    const float pan_u = std::min(room_u, su * (zoom - 1.0f) * 0.5f) * std::clamp(pan_x, -1.0f, 1.0f);
    const float pan_v = std::min(room_v, sv * (zoom - 1.0f) * 0.5f) * std::clamp(pan_y, -1.0f, 1.0f);
    c.u0 = room_u + pan_u; c.u1 = c.u0 + su;
    c.v0 = room_v + pan_v; c.v1 = c.v0 + sv;
    return c;
}

}  // namespace vibe::load_progress
