#include "engine/window.h"

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <utility>
#include <string>
#include <vector>

#include "engine/log.h"

namespace vibe {

namespace {
int g_glfw_refcount = 0;

// The desktop as the system reports it (engine/window_place.h): each monitor's work area (without the task bar) and
// its whole area, in the desktop's pixels; which of them is the primary.
void monitor_rects(std::vector<winplace::Rect>& works, std::vector<winplace::Rect>& areas, int& primary) {
    int count = 0;
    GLFWmonitor** mons = glfwGetMonitors(&count);
    GLFWmonitor* prim = glfwGetPrimaryMonitor();
    primary = 0;
    for (int i = 0; i < count; ++i) {
        winplace::Rect w, a;
        glfwGetMonitorWorkarea(mons[i], &w.x, &w.y, &w.w, &w.h);
        glfwGetMonitorPos(mons[i], &a.x, &a.y);
        if (const GLFWvidmode* mode = glfwGetVideoMode(mons[i])) { a.w = mode->width; a.h = mode->height; }
        if (w.w <= 0 || w.h <= 0) w = a;
        if (mons[i] == prim) primary = int(works.size());
        works.push_back(w); areas.push_back(a);
    }
}
winplace::Frame frame_of(GLFWwindow* w) {
    winplace::Frame f;
    glfwGetWindowFrameSize(w, &f.l, &f.t, &f.r, &f.b);
    return f;
}
}

Window::Window(const WindowConfig& cfg) {
    if (g_glfw_refcount == 0) {
        if (!glfwInit()) throw std::runtime_error("glfwInit failed");
    }
    ++g_glfw_refcount;

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

    // A player's window is made out of sight and shown once it stands where it should (engine/window_place.h).
    if (cfg.player) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    // A test run's window (not a player's) is SHOWN (the owner wants to watch test runs, 2026-12-11) but never takes the
    // keyboard from whoever is at the PC (no focus on show).
    // VIBE_TEST_HIDE=1 keeps it out of sight: never shown; it keeps its size, so the picture is drawn as always.
    const char* hide_env = std::getenv("VIBE_TEST_HIDE");
    const bool test_hidden = !cfg.player && hide_env && hide_env[0] == '1';
    if (!cfg.player) glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    if (test_hidden) { glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE); }
    window_ = glfwCreateWindow(static_cast<int>(cfg.width), static_cast<int>(cfg.height), cfg.title.c_str(), nullptr, nullptr);
    glfwDefaultWindowHints();
    if (!window_) throw std::runtime_error("glfwCreateWindow failed");
    if (cfg.player) {
        // As it was left (the settings file), on the monitors there are now; a first start: 80 % of the primary
        // monitor's work area. Then maximised, or without a frame over its monitor, if that is how it was left.
        std::vector<winplace::Rect> works, areas; int primary = 0;
        monitor_rects(works, areas, primary);
        const winplace::Rect r = winplace::fit(cfg.saved, works, frame_of(window_), primary);
        if (r.w > 0 && r.h > 0) {
            glfwSetWindowSize(window_, r.w, r.h);
            glfwSetWindowPos(window_, r.x, r.y);
            normal_ = r; normal_known_ = true;
        }
        glfwSetWindowSizeLimits(window_, winplace::kMinW, winplace::kMinH, GLFW_DONT_CARE, GLFW_DONT_CARE);
        if (cfg.borderless) { set_borderless(true); was_maximized_ = cfg.saved.maximized; }
        else if (cfg.saved.maximized) glfwMaximizeWindow(window_);
        glfwShowWindow(window_);
    }

    glfwSetWindowUserPointer(window_, this);

    if (cfg.capture_cursor) set_cursor_captured(true);

    if (glfwRawMouseMotionSupported()) {
        glfwSetInputMode(window_, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
    }
    // The mouse wheel (the weapons' ring: game/weapon_select.h). Set before ImGui's backend installs its callbacks: it
    // keeps this one and calls it, so the menu still scrolls.
    glfwSetScrollCallback(window_, [](GLFWwindow* w, double, double y) {
        if (Window* self = static_cast<Window*>(glfwGetWindowUserPointer(w))) self->scroll_acc_ += y;
    });
}

Window::~Window() {
    if (window_) glfwDestroyWindow(window_);
    if (--g_glfw_refcount == 0) glfwTerminate();
}

// VIBE_TEST_NO_CLOSE=1: a close asked for from outside (the window's X, another session's build script
// closing every running copy) is ignored; the game's own ways out (--frames, the menu) still work.
// For a measuring run on a machine where others build and close games all the time.
//
// A CLOSE FROM OUTSIDE IS NAMED IN THE LOG (2026-12-10). Twice that day a test run ended at
// "VulkanEngine::shutdown()" with no reason before it, minutes before its last frame, and its script was thought to
// have been killed. Nothing was killed (a kill leaves no shutdown in the log): the window was asked to close, and
// only its X, Alt+F4 or a program posting that request can do so. Test windows are SHOWN since ee361c10, with a
// title bar and an X, on the desktop of whoever sits at the PC; both runs show the hand of a mouse - the event
// queue held for 0.11 - 0.15 s twice (a press on the title bar holds it until the button is let go), a second
// apart, the first with the window's picture built anew - and no script of the tree or of any session ran then.
// A window somebody can see is his to close: the game obeys, and now says so, with the program that had the
// foreground, so that a run's log tells its script why it ended early (tools/dev/run.sh does not start such a run
// again). A run that must not be closed: VIBE_TEST_NO_CLOSE=1 above, or VIBE_TEST_HIDE=1 (no window to close).
static bool g_own_close = false;
static void log_outside_close(bool obeyed) {
    static int told = 0;
    if (told++ >= 3) return;      // (somebody who keeps asking: three lines say it)
    std::string who = "?";
#ifdef _WIN32
    if (HWND fg = GetForegroundWindow()) {
        DWORD pid = 0; GetWindowThreadProcessId(fg, &pid);
        char title[96] = ""; GetWindowTextA(fg, title, int(sizeof(title)));
        char path[MAX_PATH] = ""; DWORD n = MAX_PATH;
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) { QueryFullProcessImageNameA(p, 0, path, &n); CloseHandle(p); }
        who = std::string(path[0] ? path : "?") + " (pid " + std::to_string(pid) + ", \"" + title + "\")";
    }
#endif
    log::warnf("[window] CLOSED FROM OUTSIDE the game (the window's X, Alt+F4 or a program asking it to close - not --frames, not the menu): %s; in the foreground: %s",
               obeyed ? "the window closes, the run ends here" : "ignored (VIBE_TEST_NO_CLOSE), the run goes on",
               who.c_str());
}
bool Window::should_close() const {
    if (!glfwWindowShouldClose(window_)) return false;
    if (g_own_close) return true;
    static const bool no_close = std::getenv("VIBE_TEST_NO_CLOSE") != nullptr;
    log_outside_close(!no_close);
    if (no_close) { glfwSetWindowShouldClose(window_, GLFW_FALSE); return false; }
    return true;
}


void Window::poll_events() {
    glfwPollEvents();
    // Alt+Enter: the window <-> no frame over the whole monitor (the swapchain follows the new size by itself).
    const bool enter = glfwGetKey(window_, GLFW_KEY_ENTER) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_KP_ENTER) == GLFW_PRESS;
    const bool ae = enter && (glfwGetKey(window_, GLFW_KEY_LEFT_ALT) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS);
    if (ae && !alt_enter_was_) set_borderless(!borderless_);
    alt_enter_was_ = ae;
    // (that Enter is the window's until it is let go: Alt released first no longer chose the menu's entry - consume_input)
    if (ae) alt_enter_latch_ = true; else if (!enter) alt_enter_latch_ = false;
    // Where the plain window stands: what it goes back to from borderless / maximised, and what the settings file keeps.
    if (!borderless_ && !glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) && !glfwGetWindowAttrib(window_, GLFW_ICONIFIED)) {
        winplace::Rect r;
        glfwGetWindowPos(window_, &r.x, &r.y);
        glfwGetWindowSize(window_, &r.w, &r.h);
        if (r.w > 0 && r.h > 0) { normal_ = r; normal_known_ = true; }
    }
}
std::string Window::describe() const {
    char buf[256] = "no monitor";
    int fw = 0, fh = 0, ww = 0, wh = 0;
    glfwGetFramebufferSize(window_, &fw, &fh);
    glfwGetWindowSize(window_, &ww, &wh);
    if (GLFWmonitor* mon = glfwGetPrimaryMonitor()) {
        const GLFWvidmode* mode = glfwGetVideoMode(mon);
        float sx = 1.0f, sy = 1.0f;
        glfwGetMonitorContentScale(mon, &sx, &sy);
        std::snprintf(buf, sizeof(buf), "monitor '%s' %dx%d at %d Hz, scale %.2f; window %dx%d, %dx%d pixels%s", glfwGetMonitorName(mon),
                      mode ? mode->width : 0, mode ? mode->height : 0, mode ? mode->refreshRate : 0, double(sx), ww, wh, fw, fh,
                      borderless_ ? ", no frame (Alt+Enter: back to the window)" : glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) ? ", maximised" : "");
    }
    return buf;
}
void Window::set_borderless(bool on) {
    // The monitor most of the window is on (the primary when it is on none): borderless covers THAT one.
    std::vector<winplace::Rect> works, areas; int primary = 0;
    monitor_rects(works, areas, primary);
    if (areas.empty()) return;
    winplace::Rect now;
    glfwGetWindowPos(window_, &now.x, &now.y);
    glfwGetWindowSize(window_, &now.w, &now.h);
    int m = winplace::best_monitor(now, areas);
    if (m < 0) m = primary;
    if (on) {
        if (!borderless_) {
            was_maximized_ = glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) == GLFW_TRUE;
            if (was_maximized_) glfwRestoreWindow(window_);
        }
        borderless_ = true;
        glfwSetWindowAttrib(window_, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowSizeLimits(window_, GLFW_DONT_CARE, GLFW_DONT_CARE, GLFW_DONT_CARE, GLFW_DONT_CARE);
        glfwSetWindowPos(window_, areas[size_t(m)].x, areas[size_t(m)].y);
        glfwSetWindowSize(window_, areas[size_t(m)].w, areas[size_t(m)].h);
    } else {
        glfwSetWindowAttrib(window_, GLFW_DECORATED, GLFW_TRUE);
        // (back to where the window was; one that was never a window - started borderless on a first file - gets the default)
        winplace::Saved s; s.rect = normal_; s.has_rect = normal_known_;
        const winplace::Rect r = winplace::fit(s, works, frame_of(window_), m);
        glfwSetWindowSize(window_, r.w, r.h);
        glfwSetWindowPos(window_, r.x, r.y);
        glfwSetWindowSizeLimits(window_, winplace::kMinW, winplace::kMinH, GLFW_DONT_CARE, GLFW_DONT_CARE);
        borderless_ = false;
        normal_ = r; normal_known_ = true;
        if (was_maximized_) glfwMaximizeWindow(window_);
    }
}
winplace::Saved Window::placement() const {
    winplace::Saved s;
    s.mode = borderless_ ? 1 : 0;
    s.rect = normal_; s.has_rect = normal_known_;
    s.maximized = borderless_ ? was_maximized_ : glfwGetWindowAttrib(window_, GLFW_MAXIMIZED) == GLFW_TRUE;
    return s;
}
void Window::request_close() { g_own_close = true; glfwSetWindowShouldClose(window_, GLFW_TRUE); }
bool Window::has_focus() const {
    return glfwGetWindowAttrib(window_, GLFW_FOCUSED) == GLFW_TRUE;
}

void Window::framebuffer_size(uint32_t& w, uint32_t& h) const {
    int iw = 0, ih = 0;
    glfwGetFramebufferSize(window_, &iw, &ih);
    w = static_cast<uint32_t>(iw);
    h = static_cast<uint32_t>(ih);
}

void* Window::native_handle() const {
#ifdef _WIN32
    return glfwGetWin32Window(window_);
#else
    return nullptr;
#endif
}

VkSurfaceKHR_T* Window::create_surface(VkInstance_T* instance) const {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (glfwCreateWindowSurface(reinterpret_cast<VkInstance>(instance),
                                window_, nullptr, &surface) != VK_SUCCESS) {
        throw std::runtime_error("glfwCreateWindowSurface failed");
    }
    return reinterpret_cast<VkSurfaceKHR_T*>(surface);
}

void Window::set_cursor_captured(bool capture) {
    cursor_captured_ = capture;
    glfwSetInputMode(window_, GLFW_CURSOR,
                     capture ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    first_cursor_sample_ = true;  // re-anchor delta tracking
}

// ---------------------------------------------------------------------
// Bindings
// ---------------------------------------------------------------------

namespace {
struct ActionInfo { const char* label; const char* id; int key; };
// (the order of enum Action; the controller's defaults on foot are game::kFootPad, game/pad_map.h)
static_assert(game::kFootPadCount == kActionCount, "game::kFootPad follows enum Action");
static_assert(game::pad::DLeft == GLFW_GAMEPAD_BUTTON_DPAD_LEFT && game::pad::R3 == GLFW_GAMEPAD_BUTTON_RIGHT_THUMB, "pad codes are GLFW's");
const ActionInfo kActionInfo[kActionCount] = {
    { "Forward",                  "fwd",        GLFW_KEY_W },
    { "Back",                     "back",       GLFW_KEY_S },
    { "Left",                     "left",       GLFW_KEY_A },
    { "Right",                    "right",      GLFW_KEY_D },
    { "Jump / swim up",           "jump",       GLFW_KEY_SPACE },
    { "Sprint",                   "sprint",     GLFW_KEY_LEFT_SHIFT },
    { "Crouch / dive",            "crouch",     GLFW_KEY_LEFT_CONTROL },
    { "Fire",                     "fire",       InputBindings::kMouseBase + GLFW_MOUSE_BUTTON_LEFT },
    { "Aim",                      "aim",        InputBindings::kMouseBase + GLFW_MOUSE_BUTTON_RIGHT },
    { "Use",          "use",        GLFW_KEY_E },
    { "Reload",      "reload",     GLFW_KEY_R },
    { "Flashlight",               "flashlight", GLFW_KEY_F },
    { "Weapon 1: laser",          "weapon1",    GLFW_KEY_1 },
    { "Weapon 2: airstrike",      "weapon2",    GLFW_KEY_2 },
    { "Weapon 3: rifle",          "weapon3",    GLFW_KEY_3 },      // (the controller's D-pad right is the next weapon since 2026-12-05)
    { "Fly mode",                 "fly",        GLFW_KEY_V },
    { "Rocket camera",            "camera",     GLFW_KEY_C },
    { "Back to the start",        "home",       GLFW_KEY_H },
    { "Photo",                    "screenshot", GLFW_KEY_F12 },
    { "Edit: previous brush",     "brush_prev", GLFW_KEY_Q },
    { "Edit: smaller brush",      "brush_smaller", GLFW_KEY_LEFT_BRACKET },
    { "Edit: larger brush",       "brush_larger",  GLFW_KEY_RIGHT_BRACKET },
    { "Terrain wireframe",        "wireframe",  GLFW_KEY_9 },
    { "Third person",             "third_person", GLFW_KEY_T },
    { "Third person: shoulder",   "shoulder",   InputBindings::kMouseBase + GLFW_MOUSE_BUTTON_MIDDLE },
    { "Vehicle function (siren, tipper body)", "vehicle", GLFW_KEY_G },
    { "Weapon away (empty hands)", "holster", GLFW_KEY_0 },
    { "Next weapon (controller: hold = away)", "weapon_next", -1 },
    { "Previous weapon",          "weapon_prev", -1 },
    { "Map",                      "map",        GLFW_KEY_M },
};

// Dead zone on the whole stick, then the response curve (game/pad_map.h).
void shape_stick(float& x, float& y, float dead, float curve) { game::stick_shape(x, y, dead, curve); }

// VIBE_TEST_PAD="<frame>:<items>;<frame>:<items>;...": a SYNTHETIC CONTROLLER (tests - nobody holds a pad here). From
// each <frame> (consume_input's own count, ~ the game's frames) the pad is exactly the items named, comma-separated:
// buttons A B X Y LB RB BACK L3 R3 UP DOWN LEFT RIGHT (the D-pad), axes LX= LY= RX= RY= (-1..1, y down +) and
// LT= RT= (0..1); "-" nothing. It counts as a connected pad, read through the mode's table like a real one.
struct PadScriptStep { long long frame = 0; GLFWgamepadstate st{}; std::string text; };
const std::vector<PadScriptStep>& pad_script() {
    static const std::vector<PadScriptStep> steps = [] {
        std::vector<PadScriptStep> out;
        const char* e = std::getenv("VIBE_TEST_PAD");      // VIBE_TEST_PAD="<frame>:<items>;...": a synthetic controller (A B X Y LB RB BACK L3 R3 UP DOWN LEFT RIGHT, LX= LY= RX= RY= LT= RT=)
        if (!e) return out;
        std::string s(e);
        size_t at = 0;
        while (at < s.size()) {
            size_t end = s.find(';', at); if (end == std::string::npos) end = s.size();
            const std::string step = s.substr(at, end - at);
            at = end + 1;
            const size_t colon = step.find(':');
            if (colon == std::string::npos) continue;
            PadScriptStep p; p.frame = std::atoll(step.c_str()); p.text = step.substr(colon + 1);
            p.st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = p.st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0f;
            size_t q = 0;
            while (q <= p.text.size()) {
                size_t c = p.text.find(',', q); if (c == std::string::npos) c = p.text.size();
                std::string it = p.text.substr(q, c - q);
                q = c + 1;
                const size_t eq = it.find('=');
                const std::string name = it.substr(0, eq);
                const float v = eq == std::string::npos ? 1.0f : float(std::atof(it.c_str() + eq + 1));
                static const struct { const char* n; int b; } kB[] = {
                    { "A", GLFW_GAMEPAD_BUTTON_A }, { "B", GLFW_GAMEPAD_BUTTON_B }, { "X", GLFW_GAMEPAD_BUTTON_X }, { "Y", GLFW_GAMEPAD_BUTTON_Y },
                    { "LB", GLFW_GAMEPAD_BUTTON_LEFT_BUMPER }, { "RB", GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER }, { "BACK", GLFW_GAMEPAD_BUTTON_BACK },
                    { "L3", GLFW_GAMEPAD_BUTTON_LEFT_THUMB }, { "R3", GLFW_GAMEPAD_BUTTON_RIGHT_THUMB }, { "UP", GLFW_GAMEPAD_BUTTON_DPAD_UP },
                    { "DOWN", GLFW_GAMEPAD_BUTTON_DPAD_DOWN }, { "LEFT", GLFW_GAMEPAD_BUTTON_DPAD_LEFT }, { "RIGHT", GLFW_GAMEPAD_BUTTON_DPAD_RIGHT } };
                for (const auto& b : kB) if (name == b.n) p.st.buttons[b.b] = GLFW_PRESS;
                if (name == "LX") p.st.axes[GLFW_GAMEPAD_AXIS_LEFT_X] = v;
                if (name == "LY") p.st.axes[GLFW_GAMEPAD_AXIS_LEFT_Y] = v;
                if (name == "RX") p.st.axes[GLFW_GAMEPAD_AXIS_RIGHT_X] = v;
                if (name == "RY") p.st.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y] = v;
                if (name == "LT") p.st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = v * 2.0f - 1.0f;
                if (name == "RT") p.st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = v * 2.0f - 1.0f;
            }
            out.push_back(p);
        }
        return out;
    }();
    return steps;
}
} // namespace

void InputBindings::reset() {
    for (int i = 0; i < kActionCount; ++i) key[i] = kActionInfo[i].key;
    reset_pad();
}
void InputBindings::reset_pad() {
    for (int i = 0; i < kActionCount; ++i) pad[i] = game::kFootPad[i];
    for (int i = 0; i < game::kCarActCount; ++i) car_pad[i] = game::kCarPad[i].pad;
    for (int i = 0; i < game::kAirActCount; ++i) air_pad[i] = game::kAirPad[i].pad;
}
const char* action_label(Action a) { return kActionInfo[static_cast<int>(a)].label; }
const char* action_id(Action a)    { return kActionInfo[static_cast<int>(a)].id; }

std::string key_binding_name(int code) {
    if (code < 0) return "-";
    if (code >= InputBindings::kMouseBase) {
        const int b = code - InputBindings::kMouseBase;
        if (b == 0) return "Left mouse";
        if (b == 1) return "Right mouse";
        if (b == 2) return "Middle mouse";
        return "Mouse " + std::to_string(b + 1);
    }
    switch (code) {
        case GLFW_KEY_SPACE: return "Space";
        case GLFW_KEY_LEFT_SHIFT: case GLFW_KEY_RIGHT_SHIFT: return "Shift";
        case GLFW_KEY_LEFT_CONTROL: case GLFW_KEY_RIGHT_CONTROL: return "Ctrl";
        case GLFW_KEY_LEFT_ALT: case GLFW_KEY_RIGHT_ALT: return "Alt";
        case GLFW_KEY_TAB: return "Tab";
        case GLFW_KEY_ENTER: return "Enter";
        case GLFW_KEY_BACKSPACE: return "Backspace";
        case GLFW_KEY_CAPS_LOCK: return "Caps Lock";
        case GLFW_KEY_UP: return "Up";
        case GLFW_KEY_DOWN: return "Down";
        case GLFW_KEY_LEFT: return "Left";
        case GLFW_KEY_RIGHT: return "Right";
        case GLFW_KEY_INSERT: return "Insert";
        case GLFW_KEY_DELETE: return "Delete";
        case GLFW_KEY_HOME: return "Home";
        case GLFW_KEY_END: return "End";
        case GLFW_KEY_PAGE_UP: return "Page Up";
        case GLFW_KEY_PAGE_DOWN: return "Page Down";
        default: break;
    }
    if (code >= GLFW_KEY_F1 && code <= GLFW_KEY_F25) return "F" + std::to_string(code - GLFW_KEY_F1 + 1);
    if (code >= GLFW_KEY_KP_0 && code <= GLFW_KEY_KP_9) return "Num " + std::to_string(code - GLFW_KEY_KP_0);
    // A printable key: by what it prints on this keyboard layout.
    if (const char* n = glfwGetKeyName(code, 0); n && *n) {
        std::string s(n);
        if (s.size() == 1 && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 'a' + 'A');
        return s;
    }
    return "Key " + std::to_string(code);
}

const char* pad_binding_name(int code) {
    static const char* kNames[17] = { "A", "B", "X", "Y", "LB", "RB", "View", "Start", "Guide",
                                      "L3", "R3", "D-pad up", "D-pad right", "D-pad down", "D-pad left",
                                      "LT", "RT" };
    return (code >= 0 && code < 17) ? kNames[code] : "-";
}

int Window::any_key_down() const {
    for (int k = GLFW_KEY_SPACE; k <= GLFW_KEY_LAST; ++k) {
        if (k == GLFW_KEY_ESCAPE) continue;            // (Esc cancels, and is the menu's own)
        if (glfwGetKey(window_, k) == GLFW_PRESS) return k == GLFW_KEY_RIGHT_SHIFT ? GLFW_KEY_LEFT_SHIFT
                                                       : k == GLFW_KEY_RIGHT_CONTROL ? GLFW_KEY_LEFT_CONTROL
                                                       : k == GLFW_KEY_RIGHT_ALT ? GLFW_KEY_LEFT_ALT : k;
    }
    for (int b = 0; b <= GLFW_MOUSE_BUTTON_LAST; ++b)
        if (glfwGetMouseButton(window_, b) == GLFW_PRESS) return InputBindings::kMouseBase + b;
    return -1;
}

int Window::any_pad_down() const {
    GLFWgamepadstate st;
    if (pad_jid_ < 0 || !glfwGetGamepadState(pad_jid_, &st)) return -1;
    for (int b = 0; b <= GLFW_GAMEPAD_BUTTON_LAST; ++b) {
        if (game::pad_reserved(b)) continue;           // (Start: the menu's own; Guide: the system's)
        if (st.buttons[b] == GLFW_PRESS) return b;
    }
    if (st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER]  > 0.0f) return InputBindings::kPadLT;
    if (st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] > 0.0f) return InputBindings::kPadRT;
    return -1;
}

const char* Window::gamepad_name() const {
    if (pad_jid_ < 0 || !glfwJoystickIsGamepad(pad_jid_)) return "";
    const char* n = glfwGetGamepadName(pad_jid_);
    return n ? n : "";
}

// ---------------------------------------------------------------------
// One frame of input: keyboard and mouse, and the controller if there is one. Both always
// work; `using_pad` only says which was touched last (for the prompts on screen).
// ---------------------------------------------------------------------

InputFrame Window::consume_input(const InputBindings& b, game::PadMode mode) {
    InputFrame f{};
    bool kb_used = false;
    // A key or a mouse button. Shift / Ctrl / Alt: either side counts.
    auto code_down = [&](int code) {
        if (code < 0) return false;
        if (code >= InputBindings::kMouseBase)
            return glfwGetMouseButton(window_, code - InputBindings::kMouseBase) == GLFW_PRESS;
        if (glfwGetKey(window_, code) == GLFW_PRESS) return true;
        const int twin = code == GLFW_KEY_LEFT_SHIFT ? GLFW_KEY_RIGHT_SHIFT
                       : code == GLFW_KEY_LEFT_CONTROL ? GLFW_KEY_RIGHT_CONTROL
                       : code == GLFW_KEY_LEFT_ALT ? GLFW_KEY_RIGHT_ALT : -1;
        return twin >= 0 && glfwGetKey(window_, twin) == GLFW_PRESS;
    };

    // ---- the controller ----
    // The one in use stays in use while it is connected; otherwise the first one found.
    GLFWgamepadstate st{};
    bool have_pad = false;
    if (b.pad_enabled) {
        if (pad_jid_ >= 0 && glfwGetGamepadState(pad_jid_, &st)) have_pad = true;
        else {
            pad_jid_ = -1;
            for (int j = GLFW_JOYSTICK_1; j <= GLFW_JOYSTICK_LAST && !have_pad; ++j)
                if (glfwJoystickIsGamepad(j) && glfwGetGamepadState(j, &st)) { pad_jid_ = j; have_pad = true; }
        }
    }
    if (!have_pad) {
        st = GLFWgamepadstate{};
        st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0f;
    }
    ++input_frames_;
    if (const auto& script = pad_script(); !script.empty()) {      // (VIBE_TEST_PAD: the synthetic controller, above)
        static size_t shown = size_t(-1);
        size_t k = size_t(-1);
        for (size_t i = 0; i < script.size(); ++i) if (input_frames_ >= script[i].frame) k = i;
        if (k != size_t(-1)) {
            st = script[k].st; have_pad = true;
            if (k != shown) { shown = k; log::infof("[pad] test: frame %lld, the pad: %s", input_frames_, script[k].text.c_str()); }
        }
    }
    f.pad_connected = have_pad;
    f.pad_mode = mode;
    bool pad_used = false;
    // In a vehicle the walker's pad bindings are off: the mode's own table is the whole pad (game/pad_map.h).
    const bool vehicle_pad = mode == game::PadMode::Driver || mode == game::PadMode::Pilot;
    auto pad_down = [&](int code) {
        if (!have_pad || code < 0 || vehicle_pad) return false;
        if (code == InputBindings::kPadLT) return st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER]  > -0.2f;   // (-1 released .. +1 fully in)
        if (code == InputBindings::kPadRT) return st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] > -0.2f;
        return code <= GLFW_GAMEPAD_BUTTON_LAST && st.buttons[code] == GLFW_PRESS;
    };
    auto act = [&](Action a) {
        const int i = static_cast<int>(a);
        const bool k = code_down(b.key[i]), p = pad_down(b.pad[i]);
        kb_used |= k; pad_used |= p;
        return k || p;
    };

    f.fwd   = act(Action::Fwd);
    f.back  = act(Action::Back);
    f.left  = act(Action::Left);
    f.right = act(Action::Right);
    f.jump     = act(Action::Jump);
    f.crawl    = act(Action::Crouch);
    f.edit_key = act(Action::Use);
    f.brush_smaller = act(Action::BrushSmaller);
    f.brush_larger  = act(Action::BrushLarger);
    f.brush_mode_prev = act(Action::BrushPrev);
    f.brush_mode_next = act(Action::Reload);
    f.reload          = f.brush_mode_next;
    f.wireframe_key   = act(Action::Wireframe);
    f.fly_key         = act(Action::Fly);
    f.cam_key         = act(Action::Camera);
    f.mid_mouse       = glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS;
    f.home_key        = act(Action::Home);
    f.weapon1         = act(Action::Weapon1);
    f.weapon2         = act(Action::Weapon2);
    {   // (a settings file of before 2026-12-05 has the rifle on D-pad right too, where the next weapon is now: the ring wins)
        const int w3 = static_cast<int>(Action::Weapon3), wn = static_cast<int>(Action::WeaponNext);
        const bool k = code_down(b.key[w3]), p = b.pad[w3] != b.pad[wn] && pad_down(b.pad[w3]);
        kb_used |= k; pad_used |= p;
        f.weapon3 = k || p;
    }
    f.holster         = act(Action::Holster);
    f.weapon_next     = act(Action::WeaponNext);
    f.weapon_prev     = act(Action::WeaponPrev);
    if (scroll_acc_ >= 1.0 || scroll_acc_ <= -1.0) {       // (whole notches; a touchpad's fractions add up)
        f.wheel = static_cast<int>(scroll_acc_);
        scroll_acc_ -= f.wheel;
        kb_used = true;
    }
    f.flashlight      = act(Action::Flashlight);
    f.tps_key         = act(Action::ThirdPerson);
    f.shoulder_key    = act(Action::Shoulder);
    f.vehicle_key     = act(Action::Vehicle);
    f.map_key         = act(Action::Map);
    // The menu: Esc, and the controller's Start (neither can be rebound).
    {
        const bool k = glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS;
        const bool p = have_pad && st.buttons[GLFW_GAMEPAD_BUTTON_START] == GLFW_PRESS;
        kb_used |= k; pad_used |= p;
        f.menu_key = k || p;
        // (the menu's keys: game/menu_nav.h)
        auto key = [&](int c) { return glfwGetKey(window_, c) == GLFW_PRESS; };
        auto btn = [&](int b) { return have_pad && st.buttons[b] == GLFW_PRESS; };
        const float sy = have_pad ? st.axes[GLFW_GAMEPAD_AXIS_LEFT_Y] : 0.0f, sx = have_pad ? st.axes[GLFW_GAMEPAD_AXIS_LEFT_X] : 0.0f;
        f.nav.up     = key(GLFW_KEY_UP) || key(GLFW_KEY_W) || btn(GLFW_GAMEPAD_BUTTON_DPAD_UP) || sy < -0.55f;
        f.nav.down   = key(GLFW_KEY_DOWN) || key(GLFW_KEY_S) || btn(GLFW_GAMEPAD_BUTTON_DPAD_DOWN) || sy > 0.55f;
        f.nav.left   = key(GLFW_KEY_LEFT) || key(GLFW_KEY_A) || btn(GLFW_GAMEPAD_BUTTON_DPAD_LEFT) || sx < -0.55f;
        f.nav.right  = key(GLFW_KEY_RIGHT) || key(GLFW_KEY_D) || btn(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT) || sx > 0.55f;
        const bool alt = key(GLFW_KEY_LEFT_ALT) || key(GLFW_KEY_RIGHT_ALT);        // (Alt+Enter is the window's)
        f.nav.accept = (!alt && !alt_enter_latch_ && (key(GLFW_KEY_ENTER) || key(GLFW_KEY_KP_ENTER))) || key(GLFW_KEY_SPACE) || btn(GLFW_GAMEPAD_BUTTON_A);
        f.nav.back   = key(GLFW_KEY_BACKSPACE) || btn(GLFW_GAMEPAD_BUTTON_B);
    }

    // The sticks, and in a vehicle the mode's whole table (game/pad_map.h), turned into the fields the vehicle code
    // reads - the car: move_x steer, move_y throttle - brake, jump handbrake, sprint turbo, vehicle_key, edit_key out;
    // the aircraft: look_x / look_y the stick (roll, pitch), move_x rudder, move_y the throttle's rate, fire gun,
    // alt_fire bomb, crawl flares, reload gear, cam_key camera, jump brakes, edit_key out.
    bool veh_gun = false, veh_bomb = false;
    if (have_pad) {
        float mx = st.axes[GLFW_GAMEPAD_AXIS_LEFT_X],  my = st.axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
        float lx = st.axes[GLFW_GAMEPAD_AXIS_RIGHT_X], ly = st.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y];
        if (b.pad_swap_sticks) { std::swap(mx, lx); std::swap(my, ly); }
        if (vehicle_pad) {
            game::PadState ps;
            for (int i = 0; i < 15; ++i) ps.btn[i] = st.buttons[i] == GLFW_PRESS;
            ps.lt = (st.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] + 1.0f) * 0.5f;
            ps.rt = (st.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] + 1.0f) * 0.5f;
            ps.lx = mx; ps.ly = my; ps.rx = lx; ps.ry = ly;
            for (int i = 0; i < 15; ++i) if (ps.btn[i] && !game::pad_reserved(i)) pad_used = true;
            if (game::trigger_shape(ps.lt) > 0.0f || game::trigger_shape(ps.rt) > 0.0f) pad_used = true;
            if (mode == game::PadMode::Driver) {
                const game::CarPad c = game::car_pad(ps, b.car_pad, b.pad_deadzone);
                f.car = c;
                f.move_x = c.steer;
                f.move_y = c.throttle - c.brake;
                f.jump |= c.handbrake;
                f.vehicle_key |= c.function;
                f.edit_key |= c.exit;
                shape_stick(lx, ly, b.pad_deadzone, b.pad_curve);      // (the right stick: looking round)
                f.look_x = lx; f.look_y = ly;
            } else {
                const game::AirPad a = game::air_pad(ps, b.air_pad, b.pad_deadzone);
                f.air = a;
                f.look_x = a.roll; f.look_y = a.pitch;                  // (pilot.cpp: the stick, from look_x / look_y on a pad)
                f.move_x = a.yaw; f.move_y = a.throttle_rate;
                f.crawl |= a.flares;
                f.reload |= a.gear; f.brush_mode_next |= a.gear;
                f.cam_key |= a.camera;
                f.jump |= a.brakes;
                f.edit_key |= a.exit;
                veh_gun = a.gun; veh_bomb = a.bomb;
            }
            if (mx * mx + my * my > b.pad_deadzone * b.pad_deadzone || lx * lx + ly * ly > b.pad_deadzone * b.pad_deadzone) pad_used = true;
        } else {
            shape_stick(mx, my, b.pad_deadzone, 1.0f);              // walking: linear
            shape_stick(lx, ly, b.pad_deadzone, b.pad_curve);
            f.move_x = mx; f.move_y = -my;                          // (up on the stick is -1)
            f.look_x = lx; f.look_y = ly;
            if (mx != 0.0f || my != 0.0f || lx != 0.0f || ly != 0.0f) pad_used = true;
            // The same as keys too, for everything that only knows keys (fly mode, the network).
            f.fwd   |= f.move_y > 0.35f;  f.back |= f.move_y < -0.35f;
            f.right |= f.move_x > 0.35f;  f.left |= f.move_x < -0.35f;
        }
    }

    // Sprint. On the controller one press of the stick keeps it going until the stick is let
    // go (holding a stick down while steering with it is hard on the thumb). Driving: the turbo, held.
    {
        const int si = static_cast<int>(Action::Sprint);
        const bool k = code_down(b.key[si]), p = pad_down(b.pad[si]);
        kb_used |= k; pad_used |= p;
        if (vehicle_pad) {
            pad_sprint_latch_ = false;
        } else if (b.pad_sprint_toggle) {
            if (p && !prev_pad_sprint_) pad_sprint_latch_ = !pad_sprint_latch_;
            if (f.move_x * f.move_x + f.move_y * f.move_y < 0.04f) pad_sprint_latch_ = false;
        } else {
            pad_sprint_latch_ = p;
        }
        prev_pad_sprint_ = p;
        f.sprint = k || pad_sprint_latch_ || f.car.boost;
    }

    bool fire_now = act(Action::Fire) || veh_gun;
    f.fire = fire_now && !prev_fire_;  // rising edge
    f.fire_held = fire_now;             // level (held)
    prev_fire_ = fire_now;
    // Aim - also the sculpt brush's alternate "lower" gesture (fire = raise / current mode). Flying: the bomb.
    f.alt_fire_held = act(Action::Aim) || veh_bomb;
    // VIBE_TEST_PAD / VIBE_LOG_PAD=1: what the mode's table made of the pad, twice a second
    if (static const bool lp = std::getenv("VIBE_TEST_PAD") || std::getenv("VIBE_LOG_PAD"); lp && have_pad && input_frames_ % 30 == 0) {      // VIBE_LOG_PAD=1: what the controller's table of the mode made of the pad, twice a second
        if (mode == game::PadMode::Driver)
            log::infof("[pad] driver: throttle %.2f brake %.2f steer %+.2f handbrake %d turbo %d function %d out %d camera %d look-back %d lights %d look %+.2f %+.2f",
                       double(f.car.throttle), double(f.car.brake), double(f.car.steer), int(f.car.handbrake), int(f.car.boost), int(f.car.function), int(f.car.exit),
                       int(f.car.camera), int(f.car.look_back), int(f.car.lights), double(f.look_x), double(f.look_y));
        else if (mode == game::PadMode::Pilot)
            log::infof("[pad] pilot: pitch %+.2f roll %+.2f rudder %+.2f throttle-rate %+.2f gun %d bomb %d flares %d out %d camera %d gear %d flaps %d/%d lights %d afterburner %d brakes %d",
                       double(f.air.pitch), double(f.air.roll), double(f.air.yaw), double(f.air.throttle_rate), int(f.air.gun), int(f.air.bomb), int(f.air.flares), int(f.air.exit),
                       int(f.air.camera), int(f.air.gear), int(f.air.flaps_up), int(f.air.flaps_down), int(f.air.lights), int(f.air.afterburner), int(f.air.brakes));
        else
            log::infof("[pad] %s: move %+.2f %+.2f look %+.2f %+.2f jump %d use %d fire %d aim %d",
                       mode == game::PadMode::Passenger ? "passenger" : mode == game::PadMode::Menu ? "menu" : "foot",
                       double(f.move_x), double(f.move_y), double(f.look_x), double(f.look_y), int(f.jump), int(f.edit_key), int(f.fire_held), int(f.alt_fire_held));
    }

    // Photo: rising edge. The engine writes a numbered file in screenshots/.
    bool ss_now = act(Action::Screenshot);
    f.screenshot = ss_now && !prev_screenshot_;
    prev_screenshot_ = ss_now;

    double cx = 0.0, cy = 0.0;
    glfwGetCursorPos(window_, &cx, &cy);
    if (first_cursor_sample_) {
        last_cursor_x_ = cx;
        last_cursor_y_ = cy;
        first_cursor_sample_ = false;
    }
    f.mouse_dx = cx - last_cursor_x_;
    f.mouse_dy = cy - last_cursor_y_;
    last_cursor_x_ = cx;
    last_cursor_y_ = cy;
    if (f.mouse_dx * f.mouse_dx + f.mouse_dy * f.mouse_dy > 4.0) kb_used = true;   // (not a nudge of the desk)
    if (b.invert_mouse_y) f.mouse_dy = -f.mouse_dy;

    // Which one is in the hands of the player: the last one touched.
    if (pad_used) using_pad_ = true;
    else if (kb_used || !have_pad) using_pad_ = false;
    f.using_pad = using_pad_;

    return f;
}

} // namespace vibe
