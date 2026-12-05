#pragma once
// The loading screen, as the rest of the engine sees it (docs/ARCHITECTURE.md "The loading screen").
// The screen: vk_engine/loader_screen.cpp. Its arithmetic: engine/load_progress.h. The picture before
// the graphics device exists: vk_engine/loader_early.cpp.
//
// Start-up runs on the main thread, step after step, and the screen is painted by a thread of
// its own meanwhile. Every step that can take a while calls loader::pump() as it goes: it reads
// the window's messages (and, where there is no painting thread, draws a frame) when enough time
// has passed since the last call, and is a clock read otherwise. It does nothing on another
// thread, after start-up, or while a frame is being drawn - it may be called from anywhere.
#include <cstdint>
#include <string>

namespace vibe::loader {

// The stages of start-up, in the order they run (the table with their words and measured
// seconds: loader_screen.cpp kStages - keep in step).
enum Stage {
    kStart = 0,      // window, sound, graphics device
    kLandscape,      // heights, water, roads' shelves
    kPlaces,         // buildings, vehicles
    kForests,        // rocks, trees, plants
    kTextures,
    kLight,          // ray tracing structures
    kShaders,        // pipelines
    kShadows,
    kEffects,        // post, water
    kModels,         // weapon, aircraft, vegetation pipelines, UI
    kShaderWait,     // a first start only: the lite terrain shader
    kStageCount
};

void stage(Stage s);                  // this stage starts now (only forward)
void note(const char* words);         // a detail for the stage line ("" = the stage's own words)
void pump();                          // see above

// ---- the loading screen's own thread (loader_early.cpp; Windows: it paints the window with GDI) ----
// early_begin: reads the two pictures on a thread of its own and, on Windows, paints the loading
// screen in the window from then on - through the whole of start-up, whatever the main thread is
// busy with - until early_end (called when the game's first frame is about to be presented).
void early_begin(void* native_window);
void early_end();
bool paints();                        // that thread is painting (false: the Vulkan loader must draw)
double anim_seconds();                // the clock of the screen's moving parts (since early_begin)
// What the screen shows now (loader_screen.cpp; any thread). known false: before the bar can say anything.
struct Shown {
    bool known = false;
    float progress = 0.0f;
    std::string words;
    bool first_start = false;
    const char* tip = "";
    float tip_alpha = 0.0f;
};
Shown shown_now();
// The pictures as read (RGBA8; nullptr when the file is missing). which: 0 panels, 1 wordmark.
// Valid until art_free().
const unsigned char* art_pixels(int which, int& w, int& h);
void art_free();
// The last picture the thread painted (BGRA, top row first), once early_end has been called:
// the Vulkan side fades it away over the game's first frames. nullptr: nothing was painted.
const uint32_t* last_frame(int& w, int& h);
// For the log.
struct PaintStats {
    double first_paint_s = -1.0;      // from early_begin to the first picture in the window (-1: none)
    int    frames = 0;                // pictures painted
    double longest_gap_s = 0.0;       // the longest time between two
    int    clips = 0;                 // moving clips read
    double clips_first_s = -1.0;      // when they began to play
    int    clip_updates = 0;          // times the panels were set anew
    int    clips_shown = 0;           // different clips that have had a panel
    int    clips_failed = 0;          // clips with a picture that could not be read (each is in the log)
};
void paint_stats(PaintStats& s);

}  // namespace vibe::loader
