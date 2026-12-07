// The HUD's set per view (engine/vk_engine/hud_mode.h): what each mode shows - since the 2026-12-07
// restyle also the wallet's amount (top right), which every playing view shows and the full-screen
// and rocket views hide.
#include <catch2/catch_test_macros.hpp>

#include "engine/vk_engine/hud_mode.h"

using namespace vibe;

TEST_CASE("hud: the cash shows in every playing view, not over a map or the rocket's camera", "[hud]") {
    for (HudMode m : { HudMode::OnFoot, HudMode::Driving, HudMode::Riding, HudMode::Boarding }) CHECK(hud_set_for(m).cash);
    CHECK_FALSE(hud_set_for(HudMode::FullScreen).cash);
    CHECK_FALSE(hud_set_for(HudMode::RocketView).cash);
}

TEST_CASE("hud: the weapon bar only where a weapon can be in the hand", "[hud]") {
    CHECK(hud_set_for(HudMode::OnFoot).weapon);
    CHECK(hud_set_for(HudMode::Riding).weapon);
    CHECK_FALSE(hud_set_for(HudMode::Driving).weapon);
    CHECK_FALSE(hud_set_for(HudMode::Boarding).weapon);
    CHECK_FALSE(hud_set_for(HudMode::FullScreen).weapon);
    // (health and minimap stay at the wheel)
    CHECK(hud_set_for(HudMode::Driving).health);
    CHECK(hud_set_for(HudMode::Driving).minimap);
}
