// hud_mode.h - which parts of the in-game HUD a view shows.
//
// One decision per frame (VulkanEngine::hud_mode(), ui_hud.cpp) picks the mode from what the
// player is doing; every HUD element asks the set for that mode (hud_set_for) instead of
// testing the game state itself. A new view adds a mode and its line here.
#pragma once

namespace vibe {

enum class HudMode : int {
    OnFoot = 0,     // walking / flying: everything
    Driving,        // at the wheel of a car: no weapon, no crosshair; the car HUD
    Riding,         // beside the driver: may shoot, so the weapon HUD stays
    RocketView,     // the camera that rides along with the rocket: the rocket's HUD alone
    FullScreen,     // a view that covers the world (a map, a photo mode): nothing of the game HUD
    Boarding,       // getting into or out of a car (car_entry.cpp): the hands on the door - no weapon, no crosshair
    Talk,           // talking to somebody (people/talk.cpp): the film camera, subtitles - nothing of the game HUD; the body is drawn
    Cutscene,       // a story scene (story/story.cpp): its camera, letterbox and cards - nothing of the game's, no body, no weapon
};

struct HudSet {
    bool health = true;       // health panel (bottom left)
    bool weapon = true;       // the weapon bar (bottom centre), the air strike's state
    bool crosshair = true;
    bool status = true;       // frame rate, clock, weather (top left)
    bool target_bar = true;   // last hit target's health (top centre), kill flash
    bool edit = true;         // the edit-mode banner and tools
    bool vehicle = true;      // the car HUD (jeep_hud: its gauges when driving, the get-in prompt)
    bool rocket = true;       // launch prompt, count, mission panel (draw_rocket_hud)
    bool viewmodel = true;    // the player's own body + weapon in view
    bool minimap = true;      // the minimap (bottom left, over the health panel: ui/ui_map.cpp draw_minimap)
    bool cash = true;         // the wallet's amount (top right: ui_gamehud.cpp)
};

constexpr HudSet hud_set_for(HudMode m) {
    HudSet s{};
    switch (m) {
    case HudMode::OnFoot:
        break;
    case HudMode::Driving:
        s.weapon = false; s.crosshair = false; s.target_bar = false;
        break;
    case HudMode::Riding:          // (a passenger: the gun in hand, leaning out to aim - car_entry.cpp)
        s.vehicle = false;         // (no gauges - he does not drive - and no "DRIVE" prompt: the key gets him out)
        break;
    case HudMode::Boarding:
        s.weapon = false; s.crosshair = false; s.target_bar = false;      // (the body stays: viewmodel - nothing in its hands, props.cpp)
        s.vehicle = false;         // (the "DRIVE" prompt showed through the whole getting in)
        break;
    case HudMode::RocketView:
        s.health = false; s.weapon = false; s.crosshair = false; s.status = false;
        s.target_bar = false; s.edit = false; s.vehicle = false; s.viewmodel = false;
        s.minimap = false;
        s.cash = false;
        break;
    case HudMode::Talk:
        s.health = false; s.weapon = false; s.crosshair = false; s.status = false;
        s.target_bar = false; s.edit = false; s.rocket = false; s.vehicle = false;
        s.minimap = false;
        s.cash = false;
        break;
    case HudMode::FullScreen:
    case HudMode::Cutscene:
        s.health = false; s.weapon = false; s.crosshair = false; s.status = false;
        s.target_bar = false; s.edit = false; s.rocket = false; s.vehicle = false; s.viewmodel = false;
        s.minimap = false;
        s.cash = false;
        break;
    }
    return s;
}

} // namespace vibe
