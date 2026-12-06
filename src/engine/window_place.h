#pragma once
// WHERE THE GAME'S WINDOW STANDS (2026-12-06; the owner: "start the game in window mode. so we can make it smaller").
// The numbers only - no GLFW, no engine types (tests/test_window_place.cpp, tag [window]); engine/window.cpp asks.
//
//   A player's first start: a normal window (title bar, borders; dragged, resized, maximised as any window) of 80 % of
//   the monitor's WORK AREA (the desktop the system reports, without the task bar), 16:9, in its middle, never larger
//   than the work area with its frame. From then on the window comes back as it was left - its place, its size,
//   maximised or not, or borderless over the whole monitor (Alt+Enter, or Graphics > "window" in the menu) - from five
//   keys of the settings file (window_mode, window_x / y / w / h, window_maximized). A place that is on no monitor
//   any more (a monitor unplugged, another desktop resolution) is put back on one.
//   Sizes are the window's CONTENT (what the picture is drawn in), places its top left corner, in the desktop's
//   pixels. A test run (VIBE_TEST_SIZE, --frames ...) neither reads nor writes any of this.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vibe::winplace {

struct Rect { int x = 0, y = 0, w = 0, h = 0; };
// The window's frame round its content: left, top (the title bar), right, bottom.
struct Frame { int l = 0, t = 0, r = 0, b = 0; };

constexpr int kMinW = 640, kMinH = 360;         // the smallest window a player can drag it to
constexpr float kDefaultShare = 0.8f;           // of the work area, each way

// What the settings file keeps.
struct Saved {
    int  mode = 0;                               // 0 a window, 1 borderless over the whole monitor
    Rect rect;                                   // the WINDOW's content (also while borderless or maximised: where it goes back to)
    bool maximized = false;
    bool has_rect = false;                       // false: never saved (a first start) - the default place
    bool operator==(const Saved& o) const {
        return mode == o.mode && maximized == o.maximized && has_rect == o.has_rect && rect.x == o.rect.x && rect.y == o.rect.y &&
               rect.w == o.rect.w && rect.h == o.rect.h;
    }
};

inline long long overlap(const Rect& a, const Rect& b) {
    const long long w = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x), h = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
    return w > 0 && h > 0 ? w * h : 0;
}
// The monitor (or work area) most of `r` is on; -1: on none.
inline int best_monitor(const Rect& r, const std::vector<Rect>& mons) {
    int best = -1; long long most = 0;
    for (size_t i = 0; i < mons.size(); ++i) if (const long long o = overlap(r, mons[i]); o > most) { most = o; best = int(i); }
    return best;
}

// The first start's window on a work area: 80 % of it at 16:9, centred; with its frame never larger than the work area.
inline Rect default_rect(const Rect& work, const Frame& f = {}) {
    const int room_w = std::max(1, work.w - f.l - f.r), room_h = std::max(1, work.h - f.t - f.b);
    int w = std::min(int(float(work.w) * kDefaultShare), room_w), h = std::min(int(float(work.h) * kDefaultShare), room_h);
    if (w * 9 > h * 16) w = h * 16 / 9; else h = w * 9 / 16;
    w &= ~1; h &= ~1;
    Rect r;
    r.w = std::max(w, 2); r.h = std::max(h, 2);
    r.x = work.x + f.l + (room_w - r.w) / 2;
    r.y = work.y + f.t + (room_h - r.h) / 2;
    return r;
}

// A saved window on the work areas there are NOW (`works[primary]`: where it goes when it is on none): no larger than
// the one it is on, and wholly on it when less than a third of it - or its title bar - would be in sight.
inline Rect fit(const Saved& s, const std::vector<Rect>& works, const Frame& f = {}, int primary = 0) {
    if (works.empty()) return s.rect;
    primary = std::clamp(primary, 0, int(works.size()) - 1);
    if (!s.has_rect || s.rect.w < 2 || s.rect.h < 2) return default_rect(works[size_t(primary)], f);
    Rect r = s.rect;
    const Rect outer{ r.x - f.l, r.y - f.t, r.w + f.l + f.r, r.h + f.t + f.b };
    const int m = best_monitor(outer, works);
    if (m < 0) return default_rect(works[size_t(primary)], f);
    const Rect& wk = works[size_t(m)];
    const int room_w = std::max(1, wk.w - f.l - f.r), room_h = std::max(1, wk.h - f.t - f.b);
    r.w = std::min(r.w, room_w); r.h = std::min(r.h, room_h);
    const Rect now{ r.x - f.l, r.y - f.t, r.w + f.l + f.r, r.h + f.t + f.b };
    const bool little = overlap(now, wk) * 3 < (long long)now.w * now.h;
    const bool no_bar = now.y < wk.y || now.y > wk.y + wk.h - std::max(f.t, 8);
    if (little || no_bar) {
        r.x = std::clamp(r.x, wk.x + f.l, wk.x + f.l + room_w - r.w);
        r.y = std::clamp(r.y, wk.y + f.t, wk.y + f.t + room_h - r.h);
    }
    return r;
}

// The settings file's keys. One `key = value` line a call; false: not one of the window's.
inline bool is_key(const std::string& key) { return key.rfind("window_", 0) == 0 &&
    (key == "window_mode" || key == "window_x" || key == "window_y" || key == "window_w" || key == "window_h" || key == "window_maximized"); }
inline bool read_key(const std::string& key, const std::string& val, Saved& s) {
    if (!is_key(key)) return false;
    int v = 0;
    if (std::sscanf(val.c_str(), "%d", &v) != 1) return true;            // (the window's key, a bad value: left as it is)
    if (key == "window_mode") s.mode = v == 1 ? 1 : 0;
    else if (key == "window_x") s.rect.x = std::clamp(v, -100000, 100000);
    else if (key == "window_y") s.rect.y = std::clamp(v, -100000, 100000);
    else if (key == "window_w") { s.rect.w = std::clamp(v, 0, 100000); s.has_rect = s.rect.w >= 2 && s.rect.h >= 2; }
    else if (key == "window_h") { s.rect.h = std::clamp(v, 0, 100000); s.has_rect = s.rect.w >= 2 && s.rect.h >= 2; }
    else if (key == "window_maximized") s.maximized = v != 0;
    return true;
}
// The whole settings file (the window is made before the settings are loaded): its window keys.
inline Saved read_file(const char* path) {
    Saved s;
    FILE* fp = std::fopen(path, "r");
    if (!fp) return s;
    char line[512];
    while (std::fgets(line, sizeof(line), fp)) {
        if (std::strncmp(line, "window_", 7) != 0) continue;
        char key[64], val[64];
        if (std::sscanf(line, "%63[a-z_] = %63s", key, val) == 2) read_key(key, val, s);
    }
    std::fclose(fp);
    return s;
}
inline std::string write_keys(const Saved& s) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "window_mode = %d\nwindow_x = %d\nwindow_y = %d\nwindow_w = %d\nwindow_h = %d\nwindow_maximized = %d\n",
                  s.mode, s.rect.x, s.rect.y, s.has_rect ? s.rect.w : 0, s.has_rect ? s.rect.h : 0, s.maximized ? 1 : 0);
    return buf;
}

}  // namespace vibe::winplace
