// THE PAUSE MENU'S LOGIC (2026-12-06, the owner: "make a proper menu. The menu should have restart,
// location (we can select location), and settings ... make it graphically nice").
//
// Which page is open, which entry is chosen, what a key / button / click does and what the game is
// asked to do. No engine types and no drawing: the engine feeds it one Input a frame (keyboard, mouse
// and controller already merged, window.cpp `InputFrame::nav`) and draws what it says
// (vk_engine/ui/ui_pause.cpp). tests/test_menu_nav.cpp, tag [menu].
//
//   PAGES     Main (Resume, Story mode, Restart, Location, Map, Settings, Quit) -> Confirm (the restart's "are you
//             sure": Cancel is chosen first) | Location (a list as long as the level has spots) |
//             Settings (the settings window: its widgets are ImGui's, only Back is ours).
//             STORY MODE (2026-12-10, the owner) starts the story at once (its first scene: story/story.cpp);
//             the game's own start stays free play.
//   KEYS      up / down move with wrap-around on the short pages and stop at the ends of the long
//             list; accept chooses; back goes one page up and from Main resumes; toggle (Esc / Start)
//             does the same as back - so Esc always leads out, one page at a time.
//   MOUSE     the entry under a MOVING pointer is the chosen one (a pointer lying still does not take
//             the choice back from the keys); a click on an entry chooses it.
//   HELD      a direction held repeats (Repeat: 0.38 s, then every 0.09 s; in the long list faster).
#pragma once

#include <algorithm>
#include <cstdint>

namespace vibe::game::menu {

enum class Page : uint8_t { Closed, Main, Confirm, Location, Settings };
// What the game is asked to do by a step (at most one thing).
enum class Cmd : uint8_t { None, Resume, Restart, Travel, Quit, Map, Story };      // (Map: close the menu, open the full map - ui/ui_map.cpp; Story: start the story mode)
// Main's entries, in order. Quit is left out when the game has no way to quit (Config::quit).
enum class Item : uint8_t { Resume, Story, Restart, Location, Map, Settings, Quit, Count };
inline const char* item_label(Item i) {
    static const char* const k[] = { "RESUME", "STORY MODE", "RESTART", "LOCATION", "MAP", "SETTINGS", "QUIT" };
    return k[int(i) < int(Item::Count) ? int(i) : 0];
}

struct Config {
    int  locations = 0;      // how many spots the Location page lists
    bool quit = true;        // Main has "Quit"
    int  visible = 9;        // rows of the Location list on screen (for its scrolling)
};

// One frame's input: edges (true on the frame it happens), the pointer's entry.
struct Input {
    bool up = false, down = false;
    bool accept = false, back = false, toggle = false;
    int  hover = -1;         // the entry under the pointer (-1: none)
    bool pointer_moved = false;
    bool click = false;      // the left button went down (on `hover`)
    int  wheel = 0;          // the mouse wheel's notches (+ up): the long list scrolls
};

struct State {
    Page page = Page::Closed;
    int  sel = 0;            // the chosen entry of the open page
    int  main_sel = 0;       // Main's choice, kept while a page under it is open
    int  scroll = 0;         // Location: the first row on screen
    int  travel = -1;        // the spot of the last Cmd::Travel
    bool open() const { return page != Page::Closed; }
};

inline int main_count(const Config& c) { return c.quit ? int(Item::Count) : int(Item::Count) - 1; }
inline int count(const State& s, const Config& c) {
    switch (s.page) {
    case Page::Main:     return main_count(c);
    case Page::Confirm:  return 2;              // 0 cancel, 1 restart
    case Page::Location: return c.locations;
    default:             return 0;
    }
}

inline void open(State& s, Page p = Page::Main) {
    s.page = p; s.sel = 0; s.scroll = 0; s.travel = -1;
    if (p == Page::Main) s.main_sel = 0;
}
inline void close(State& s) { s.page = Page::Closed; }

// Keeps the chosen row of the long list on screen.
inline void keep_visible(State& s, const Config& c) {
    const int vis = std::max(c.visible, 1);
    if (s.sel < s.scroll) s.scroll = s.sel;
    if (s.sel >= s.scroll + vis) s.scroll = s.sel - vis + 1;
    s.scroll = std::clamp(s.scroll, 0, std::max(0, c.locations - vis));
}

namespace detail {
inline void to_main(State& s) { s.page = Page::Main; s.sel = s.main_sel; }
inline void enter(State& s, Page p, int sel) { s.main_sel = s.sel; s.page = p; s.sel = sel; s.scroll = 0; }
}  // namespace detail

inline Cmd step(State& s, const Input& in, const Config& c) {
    if (s.page == Page::Closed) {
        if (in.toggle) open(s);
        return Cmd::None;
    }
    const int n = count(s, c);
    // back / Esc / Start: one page up; out of Main, back into the game
    if (in.back || in.toggle) {
        if (s.page == Page::Main) { close(s); return Cmd::Resume; }
        detail::to_main(s);
        return Cmd::None;
    }
    if (s.page == Page::Settings) return Cmd::None;      // (its widgets are not ours)
    if (n > 0) {
        s.sel = std::clamp(s.sel, 0, n - 1);
        const bool wrap = s.page != Page::Location;
        if (in.up && !in.down)   s.sel = s.sel > 0 ? s.sel - 1 : (wrap ? n - 1 : 0);
        if (in.down && !in.up)   s.sel = s.sel < n - 1 ? s.sel + 1 : (wrap ? 0 : n - 1);
        if (in.hover >= 0 && in.hover < n && (in.pointer_moved || in.click)) s.sel = in.hover;
        if (s.page == Page::Location) {
            if (in.up || in.down) keep_visible(s, c);
            if (in.wheel != 0) s.scroll = std::clamp(s.scroll - in.wheel * 2, 0, std::max(0, c.locations - std::max(c.visible, 1)));
        }
    }
    const bool chosen = n > 0 && (in.accept || (in.click && in.hover == s.sel));
    if (!chosen) return Cmd::None;
    switch (s.page) {
    case Page::Main:
        switch (Item(s.sel)) {
        case Item::Resume:   close(s); return Cmd::Resume;
        case Item::Restart:  detail::enter(s, Page::Confirm, 0); return Cmd::None;
        case Item::Location: detail::enter(s, Page::Location, 0); return Cmd::None;
        case Item::Story:    close(s); return Cmd::Story;
        case Item::Map:      close(s); return Cmd::Map;
        case Item::Settings: detail::enter(s, Page::Settings, 0); return Cmd::None;
        case Item::Quit:     return Cmd::Quit;
        default:             return Cmd::None;
        }
    case Page::Confirm:
        if (s.sel == 1) { close(s); return Cmd::Restart; }
        detail::to_main(s);
        return Cmd::None;
    case Page::Location:
        s.travel = s.sel;
        close(s);
        return Cmd::Travel;
    default:
        return Cmd::None;
    }
}

// A held direction, as presses: at once, after `first` seconds, then every `again`.
struct Repeat {
    float t = 0.0f;
    bool  was = false;
    bool step(bool held, float dt, float first = 0.38f, float again = 0.09f) {
        if (!held) { was = false; t = 0.0f; return false; }
        if (!was) { was = true; t = first; return true; }
        t -= dt;
        if (t <= 0.0f) { t += again; if (t < 0.0f) t = 0.0f; return true; }
        return false;
    }
};

// The fade of the whole menu (0 hidden .. 1 shown): in over `in_s`, out over `out_s`.
inline float fade_step(float a, bool shown, float dt, float in_s = 0.16f, float out_s = 0.12f) {
    a += (shown ? dt / in_s : -dt / out_s);
    return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
}

// ---- travelling to a spot: out to black, the move, the wait for the place, in again ----
//   Out    the picture fades to black (kOut s)
//   Hold   the player stands at the place, frozen, behind black, while it streams in: at least kHoldMin
//          seconds AND kHoldFrames frames, at most kHoldMax; the engine then sets him down
//   In     the picture comes back (kIn s)
struct Travel {
    enum Stage : uint8_t { Idle, Out, Hold, In };
    static constexpr float kOut = 0.22f, kHoldMin = 0.45f, kHoldMax = 4.0f, kIn = 0.35f;
    static constexpr int   kHoldFrames = 24;
    Stage stage = Idle;
    float t = 0.0f;
    float t_hold = 0.0f;     // how long the last Hold took (for the log)
    int   frames = 0;
    int   spot = -1;
    bool busy() const { return stage != Idle; }
    void start(int to) { stage = Out; t = 0.0f; frames = 0; spot = to; }
    // How black the screen is (0..1).
    float black() const {
        switch (stage) {
        case Out:  return std::min(t / kOut, 1.0f);
        case Hold: return 1.0f;
        case In:   return 1.0f - std::min(t / kIn, 1.0f);
        default:   return 0.0f;
        }
    }
    // One frame. Returns what the engine must do NOW: 1 move the player to the spot (behind black),
    // 2 set him down for good (the place is there, or the wait is over), 0 nothing.
    // `ready`: the engine says the place has streamed in.
    int step(float dt, bool ready) {
        if (stage == Idle) return 0;
        t += dt;
        if (stage == Out) {
            if (t < kOut) return 0;
            stage = Hold; t = 0.0f; frames = 0;
            return 1;
        }
        if (stage == Hold) {
            ++frames;
            if ((t >= kHoldMin && frames >= kHoldFrames && ready) || t >= kHoldMax) { stage = In; t_hold = t; t = 0.0f; return 2; }
            return 0;
        }
        if (t >= kIn) { stage = Idle; t = 0.0f; spot = -1; }
        return 0;
    }
};

}  // namespace vibe::game::menu
