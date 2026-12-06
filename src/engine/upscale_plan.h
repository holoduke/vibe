#pragma once
// WHICH UPSCALER RESOLVES THE FRAME, AND AT WHAT SIZE THE WORLD IS DRAWN FOR IT (2026-12-06).
//
// The owner, on the AMD machine: "Screen is very blocky." The copy of the game there had been built in a work tree
// whose external/ submodules were empty: no FSR in the exe at all. Nothing said so - `fsr2_enabled` and
// `fsr_backend = 1` still asked for it, so the world was drawn at 77 % of the window, moved a whole render pixel
// from frame to frame for an upscaler that was not there, and enlarged by plain filtering: stair-stepped edges,
// crawling pixels. The rule since: what the settings ASK for and what this exe CAN do are two things, decided in
// one place (`resolve`), once, after the settings are loaded (setup.cpp `apply_vendor_upscaler_defaults`):
//   - FSR 3 asked, not there (not built in, or its DLL does not load) -> FSR 2 when that is built in;
//   - no upscaler at all -> the upscaler switch goes off for this run (no sub-pixel motion and no texture bias
//     meant for one), the world is drawn at the window's size, and the log says so in words.
// The render size for an upscaler that IS there: `render_scale` below (the FSR floor lives here too).
#include <algorithm>

namespace vibe::upscale_plan {

// rt_.fsr_backend: 0 = FSR 2 (static library), 1 = FSR 3 (DLLs), 2 = DLSS. kNone: nothing can resolve the frame.
constexpr int kNone = -1;

// The backend that will run for the one asked for. `fsr3_ok` / `fsr2_ok`: this exe can run it.
// (DLSS that cannot run is not decided here: frame.cpp falls to FSR 2 for it, as before - `dlss_ok` only says
//  whether that fall has somewhere to land.)
constexpr int resolve(int asked, bool fsr3_ok, bool fsr2_ok, bool dlss_ok) {
    if (asked == 2) return dlss_ok ? 2 : (fsr2_ok ? 0 : (fsr3_ok ? 1 : kNone));
    if (asked == 1) return fsr3_ok ? 1 : (fsr2_ok ? 0 : kNone);
    return fsr2_ok ? 0 : (fsr3_ok ? 1 : kNone);
}

// The share of the window the world is drawn at. `upscaler_on` = the settings ask for an upscaler,
// `backend` = what resolve() gave. Without an upscaler that can run: the window's size, whatever the wish
// (a smaller picture would only be enlarged by filtering). FSR 3 never below its floor.
constexpr float render_scale(float wish, bool upscaler_on, int backend, float fsr_floor) {
    float sc = std::max(0.1f, wish);
    if (!upscaler_on) return sc;                  // (the plain path: the slider is the user's own choice)
    if (backend == kNone) return 1.0f;
    if (backend == 1) sc = std::max(sc, fsr_floor);
    return sc;
}

}  // namespace vibe::upscale_plan
