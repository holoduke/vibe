#pragma once

#include <cstdint>
#include <string>

#include "game/pad_map.h"      // (the controller per mode: car, aircraft, on foot)
#include "engine/window_place.h"   // (where the window stands: the default, what the settings file keeps)

struct GLFWwindow;
struct VkSurfaceKHR_T;
struct VkInstance_T;

namespace vibe {

struct WindowConfig {
    uint32_t width = 1280;
    uint32_t height = 720;
    std::string title = "Vibe";
    bool capture_cursor = false;
    // A PLAYER's start (engine/window_place.h; width / height unused): a normal window - title bar, borders, resizable -
    // at `saved`'s place, or 80 % of the monitor's work area when nothing was saved; `borderless`: no frame, covering
    // the whole monitor it stands on at the desktop's own resolution (Alt+Enter goes back and forth).
    // Not a player's (a test run): a width x height window where the system puts it, as always.
    bool player = false;
    bool borderless = false;
    winplace::Saved saved;
};

// Everything the player can do that has a key or a button. The order is the order of the
// list in the menu (Controls); the names in window.cpp (kActionInfo) follow it.
enum class Action : int {
    Fwd, Back, Left, Right, Jump, Sprint, Crouch, Fire, Aim, Use, Reload, Flashlight,
    Weapon1, Weapon2, Weapon3, Fly, Camera, Home, Screenshot, BrushPrev, BrushSmaller, BrushLarger, Wireframe,
    ThirdPerson, Shoulder,
    Vehicle,
    Holster, WeaponNext, WeaponPrev,     // (2026-12-05: empty hands; the next / previous in the ring laser - tablet - rifle - empty hands: game/weapon_select.h)
    Map,                                 // (2026-12-07: the full map, M - ui/ui_map.cpp)
    Count
};
inline constexpr int kActionCount = static_cast<int>(Action::Count);

// What is bound to what, and how the controller behaves. Kept by the engine (saved with the
// settings) and handed to Window::consume_input every frame.
//   key[]: a GLFW key code, or kMouseBase + mouse button, or -1 (nothing)
//   pad[]: a GLFW gamepad button 0..14, kPadLT / kPadRT for the triggers, or -1 - on foot (and as a passenger)
//   car_pad[] / air_pad[]: the same codes, the pad's whole layout while driving / flying (game/pad_map.h)
struct InputBindings {
    static constexpr int kMouseBase = 1000;
    static constexpr int kPadLT = game::pad::LT, kPadRT = game::pad::RT;
    int key[kActionCount];
    int pad[kActionCount];
    int car_pad[game::kCarActCount];
    int air_pad[game::kAirActCount];    bool  invert_mouse_y   = false;
    bool  pad_enabled      = true;
    float pad_look_speed   = 200.0f;  // degrees a second at full stick
    float pad_look_ratio_y = 0.65f;   // up / down, as a part of that
    bool  pad_invert_y     = false;
    float pad_deadzone     = 0.16f;   // of the stick's travel
    float pad_curve        = 1.8f;    // 1 = linear; higher = finer near the centre
    bool  pad_sprint_toggle = true;   // one press sprints until the stick is let go
    bool  pad_swap_sticks  = false;   // left-handed: look left, move right
    int   pad_aim_assist   = 2;       // aim assist on the controller: 0 off, 1 light, 2 normal, 3 strong (game/aim_assist.h)
    InputBindings() { reset(); }
    void reset();                      // the bindings only (not the controller's tuning)
    void reset_pad();                  // the controller's bindings only, every mode
};
// For the menu and the settings file: "Jump" / "jump" for an action; "Space", "Mouse 1",
// "A", "RT" for a binding ("-" for none).
const char* action_label(Action a);
const char* action_id(Action a);
std::string key_binding_name(int code);
const char* pad_binding_name(int code);

struct InputFrame {
    // Movement as an amount (controller's stick; 0 when the keys are used): x right, y forward.
    float move_x = 0.0f, move_y = 0.0f;
    // The look stick, after dead zone and curve: x right, y down (-1..1).
    float look_x = 0.0f, look_y = 0.0f;
    bool flashlight = false;    // F, level; the engine edge-detects
    bool reload = false;        // R, level
    bool pad_connected = false;
    bool using_pad = false;     // the controller was the last thing touched
    bool fwd = false, back = false, left = false, right = false;
    bool jump = false;
    bool sprint = false;    // Left Shift — 1.5× walk speed
    bool crawl = false;     // Left Ctrl — 0.4× walk speed (sprint wins if both)
    bool menu_key = false;  // ESC; engine edge-detects to toggle pause
    bool edit_key = false;  // E; engine edge-detects to toggle terrain edit mode
    bool brush_smaller = false; // `[` — level; engine shrinks brush while held
    bool brush_larger  = false; // `]` — level; engine grows brush while held
    bool brush_mode_prev = false; // Q; engine edge-detects to cycle brush mode
    bool brush_mode_next = false; // R; engine edge-detects to cycle brush mode
    bool wireframe_key = false;   // 9; engine edge-detects to toggle terrain wireframe
    bool home_key = false;        // H; engine edge-detects: back to the home spot
    bool mid_mouse = false;       // the middle mouse button, held (not bindable): flying, the next camera
    bool cam_key = false;         // C; engine edge-detects: the rocket camera
    bool map_key = false;         // M; engine edge-detects: the full map (ui/ui_map.cpp)
    bool fly_key = false;         // V; engine edge-detects to toggle fly mode
    bool weapon1 = false, weapon2 = false, weapon3 = false;   // 1 / 2 / 3: laser gun / airstrike tablet / rifle
    bool holster = false;         // 0: the weapon away (empty hands) or back in the hand; level, the engine edge-detects
    bool weapon_next = false, weapon_prev = false;   // level; on the controller the next one is tap / hold (game/weapon_select.h PadTapHold)
    int  wheel = 0;               // the mouse wheel's notches since the last frame: + up (the previous weapon), - down (the next)
    bool tps_key = false;         // T; engine edge-detects: third person on / off (tps.cpp)
    bool vehicle_key = false;     // G: the vehicle's own function (an ambulance's siren, a tipper's body; jeep.cpp car_work_tick)
    bool shoulder_key = false;    // middle mouse; engine edge-detects: the third-person camera's other shoulder
    bool fire = false;     // left mouse, edge-triggered (one click = one)
    bool fire_held = false; // left mouse, level (true while button is down)
    bool alt_fire_held = false; // right mouse, level (true while button is down)
                                // — used by sculpt brush as "lower" alt
    bool screenshot = false;// F12, edge-triggered
    double mouse_dx = 0.0;
    double mouse_dy = 0.0;
    // The pad as the mode's table read it (game/pad_map.h); all zero on foot. Also already turned into the fields above
    // that the vehicle code reads (move_x / move_y, jump, sprint, ...), so these are for what has no such field.
    game::PadMode pad_mode = game::PadMode::Foot;
    game::CarPad car{};
    game::AirPad air{};
    // The menu's own keys, levels (the engine makes presses of them: game/menu_nav.h). Fixed, not bindable, read from the
    // keyboard (arrows / W S, Enter / Space, Backspace) and straight from the pad (D-pad / left stick, A, B) in every mode.
    struct Nav { bool up = false, down = false, left = false, right = false, accept = false, back = false; } nav;
};

class Window {
public:
    explicit Window(const WindowConfig& cfg);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    GLFWwindow* handle() const { return window_; }
    bool should_close() const;
    void poll_events();

    void framebuffer_size(uint32_t& w, uint32_t& h) const;
    // Alt+Enter (read in poll_events), and the menu's Graphics > "window": between the window (as the player left
    // it: its place, its size, maximised or not) and no frame over the whole monitor the window stands on.
    void set_borderless(bool on);
    bool borderless() const { return borderless_; }
    // What the settings file keeps of the window (engine/window_place.h): its mode, and the WINDOW's place and size
    // also while it is borderless or maximised.
    winplace::Saved placement() const;
    // For the log: the primary monitor's name, mode and scale, and the window's size in pixels.
    std::string describe() const;
    // Set by main() before the engine starts: nobody asked for a test run (--frames, --screenshot, --autodemo,
    // VIBE_TEST_SIZE, VIBE_TEST_HOLD), so a player started the game: its window is the player's own (window_place.h).
    static inline bool player_launch = false;
    VkSurfaceKHR_T* create_surface(VkInstance_T* instance) const;
    // Native window handle (HWND on Windows) - for creating the surface
    // through Streamline's proxy, which has to know the window.
    void* native_handle() const;

    // Read accumulated input since the last call, then clear edge-triggered bits.
    // `mode`: how the pad is read (game/pad_map.h) - the player's state of the last frame.
    InputFrame consume_input(const InputBindings& b, game::PadMode mode = game::PadMode::Foot);
    // For "press a key" in the menu: the first key / mouse button (or controller button)
    // that is down now, or -1.
    int any_key_down() const;
    int any_pad_down() const;
    // The connected controller's name ("" if none), and whether it was the last thing used.
    const char* gamepad_name() const;
    bool using_gamepad() const { return using_pad_; }

    void set_cursor_captured(bool capture);
    bool cursor_captured() const { return cursor_captured_; }
    bool has_focus() const;

    void request_close();

private:
    GLFWwindow* window_ = nullptr;
    bool borderless_ = false;
    bool alt_enter_was_ = false;
    bool alt_enter_latch_ = false;   // Alt+Enter was pressed and Enter is still down: that Enter is not the menu's (consume_input)
    winplace::Rect normal_;          // the window's content while it is a plain window (not borderless, maximised or minimised)
    bool normal_known_ = false;
    bool was_maximized_ = false;     // ... and whether it was maximised when it went borderless
    bool cursor_captured_ = false;
    double last_cursor_x_ = 0.0;
    double last_cursor_y_ = 0.0;
    bool first_cursor_sample_ = true;
    bool fire_edge_ = false;
    bool prev_fire_ = false;
    bool prev_screenshot_ = false;
    int  pad_jid_ = -1;          // the controller in use (a GLFW joystick id)
    bool using_pad_ = false;
    bool pad_sprint_latch_ = false;
    bool prev_pad_sprint_ = false;
    double scroll_acc_ = 0.0;      // the mouse wheel since the last consume_input (a GLFW scroll callback; ImGui's own chains to it)
    long long input_frames_ = 0;   // consume_input calls (VIBE_TEST_PAD's clock)
};

} // namespace vibe
