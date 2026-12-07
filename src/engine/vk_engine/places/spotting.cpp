// THE PLANE SPOTTERS' VIEWPOINT - its behaviour (2026-12-07; the place itself is a package: assets/places/spotting,
// tools/spotting/make_spotting.py, engine/spotting.h has the numbers both need).
//
//   spot_use   E at the caravan's counter (on foot, within kReach of it): buys the item the prompt offers - the cash
//              is the one wallet (player_cash(), race_game.cpp; mg::kPocketMoney to begin with); the next press offers
//              the next thing on the chalkboard. Not enough cash: it says so, nothing is taken.
//   spot_hud   the prompt at the counter ("E  BUY A COFFEE  $3"), and for a few seconds what was bought and the cash
//              left (the doors' and the jukebox's look).
// Its people (the vendor, spotters with binoculars and cameras at the fence and on the ladders, people at the tables)
// are the package's nav file, added to the NPC world as every site (npc_world.cpp); its parked cars are players'
// cars (jeep.cpp init_jeep, "THE SPOTTERS' CARS"). Local to each machine: what one player buys is his own.
// Hooks: VIBE_TEST_SPOT_BUY=<frame>[,<n>] (n purchases from that frame on, one every 30 frames, as if E was pressed at the
// counter wherever the player stands - the log says what was bought).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/spotting.h"
#include "engine/world_places.h"
#include "game/minigame.h"

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace vibe {

long long& player_cash();      // (race_game.cpp: the one wallet)

namespace {
struct SpotState {
    int next = 0;              // the item the prompt offers
    double said_t = -100.0;    // when the last purchase (or "not enough") was
    std::string said;
    bool short_of = false;
};
SpotState& SS() { static SpotState s; return s; }
glm::vec3 spot_at() { return places::home().origin(spotting::kId, spotting::kAt); }
}  // namespace

static bool spot_in_reach(glm::vec3 p, bool driving) {
    if (driving || !globe::current().home) return false;
    return spotting::at_counter(glm::vec2(p.x, p.z), spot_at()) && std::abs(p.y - spot_at().y) < 3.0f;
}

bool VulkanEngine::spot_use() {
    const bool driving = jeep_ && jeep_->driving;
    static const char* tb = std::getenv("VIBE_TEST_SPOT_BUY");      // VIBE_TEST_SPOT_BUY=<frame>[,<n>]: buys at the counter from that frame on, one every 30 frames (tests)
    const bool test = tb != nullptr;
    if (!test && !spot_in_reach(player_.position, driving)) return false;
    SpotState& S = SS();
    const spotting::Item& it = spotting::kMenu[S.next % spotting::kMenuN];
    long long& cash = player_cash();
    char b[160];
    if (spotting::buy(S.next, cash)) {
        std::snprintf(b, sizeof(b), "YOU BOUGHT %s  -  $%d", it.what, it.price);
        S.short_of = false;
        S.next = (S.next + 1) % spotting::kMenuN;
    } else {
        std::snprintf(b, sizeof(b), "NOT ENOUGH CASH FOR %s ($%d)", it.what, it.price);
        S.short_of = true;
    }
    for (char* c = b; *c; ++c) *c = char(std::toupper(static_cast<unsigned char>(*c)));
    S.said = b; S.said_t = glfwGetTime();
    log::infof("[spotting] %s; cash %s", b, game::minigame::cash_text(cash).c_str());
    return true;
}

void VulkanEngine::spot_tick() {
    static const char* tb = std::getenv("VIBE_TEST_SPOT_BUY");      // (the purchases of the test hook, from that frame on)
    if (!tb) return;
    static int at = -1, n = 1, done = 0;
    if (at < 0) { at = 0; std::sscanf(tb, "%d,%d", &at, &n); }
    if (done < n && int(frame_number_) >= at + done * 30) { ++done; spot_use(); }
}

void VulkanEngine::spot_hud() {
    if (state_ != State::Playing) return;
    SpotState& S = SS();
    const bool reach = spot_in_reach(player_.position, jeep_ && jeep_->driving);
    const double since = glfwGetTime() - S.said_t;
    if (!reach && since > 4.0) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float s = hud::scale(disp.y);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    float y = disp.y * 0.62f;
    char b[160];
    if (reach) {      // (the cash itself stands top right: ui_gamehud.cpp)
        const spotting::Item& it = spotting::kMenu[S.next % spotting::kMenuN];
        std::snprintf(b, sizeof(b), "BUY %s  $%d", it.name, it.price);
        y += hud::key_prompt(dl, fs, s, disp.x * 0.5f, y, bind_label(Action::Use).c_str(), b) + 14.0f * s;
    }
    if (since < 4.0 && !S.said.empty()) {
        const float a = float(glm::clamp((4.0 - since) / 0.6, 0.0, 1.0));
        hud::message(dl, fs, s, disp.x * 0.5f, y, S.said.c_str(), S.short_of ? hud::kBad : hud::kText, a);
    }
}

}  // namespace vibe
