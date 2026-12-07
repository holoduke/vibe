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
    const float s = glm::clamp(disp.y / 1080.0f, 0.6f, 2.5f);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    const ImU32 kAccent = IM_COL32(255, 150, 40, 255), kPanel = IM_COL32(10, 12, 16, 175), kWhite = IM_COL32(245, 247, 250, 255), kGreen = IM_COL32(90, 225, 120, 255), kRed = IM_COL32(240, 80, 60, 255);
    auto text = [&](float px, ImVec2 p, ImU32 col, const char* t) {
        dl->AddText(fs, px, ImVec2(p.x + 0.06f * px, p.y + 0.06f * px), IM_COL32(0, 0, 0, 170), t);
        dl->AddText(fs, px, p, col, t);
    };
    float y = disp.y * 0.62f;
    char b[160];
    if (reach) {
        const spotting::Item& it = spotting::kMenu[S.next % spotting::kMenuN];
        std::snprintf(b, sizeof(b), "BUY %s  $%d", it.name, it.price);
        const float px = 30.0f * s, kpx = 34.0f * s;
        const ImVec2 ts = fs->CalcTextSizeA(px, 1e6f, 0.0f, b);
        const float key_w = kpx * 1.25f, w = key_w + 14.0f * s + ts.x;
        const float x0 = disp.x * 0.5f - 0.5f * w;
        dl->AddRectFilled(ImVec2(x0 - 12.0f * s, y - 8.0f * s), ImVec2(x0 + w + 12.0f * s, y + kpx + 8.0f * s), kPanel, 6.0f * s);
        dl->AddRect(ImVec2(x0, y), ImVec2(x0 + key_w, y + kpx), kAccent, 4.0f * s, 0, 2.0f * s);
        text(kpx * 0.8f, ImVec2(x0 + key_w * 0.5f - kpx * 0.22f, y + kpx * 0.08f), kAccent, "E");
        text(px, ImVec2(x0 + key_w + 14.0f * s, y + 0.5f * (kpx - px)), kWhite, b);
        y += kpx + 22.0f * s;
        std::snprintf(b, sizeof(b), "CASH  %s", game::minigame::cash_text(player_cash()).c_str());
        const ImVec2 tc = fs->CalcTextSizeA(22.0f * s, 1e6f, 0.0f, b);
        text(22.0f * s, ImVec2(disp.x * 0.5f - 0.5f * tc.x, y), kAccent, b);
        y += 34.0f * s;
    }
    if (since < 4.0 && !S.said.empty()) {
        const float a = float(glm::clamp((4.0 - since) / 0.6, 0.0, 1.0));
        const ImU32 col = S.short_of ? kRed : kGreen;
        const ImVec2 ts = fs->CalcTextSizeA(26.0f * s, 1e6f, 0.0f, S.said.c_str());
        dl->AddRectFilled(ImVec2(disp.x * 0.5f - 0.5f * ts.x - 14.0f * s, y - 6.0f * s), ImVec2(disp.x * 0.5f + 0.5f * ts.x + 14.0f * s, y + ts.y + 6.0f * s), IM_COL32(10, 12, 16, int(175 * a)), 5.0f * s);
        text(26.0f * s, ImVec2(disp.x * 0.5f - 0.5f * ts.x, y), (col & 0x00FFFFFFu) | (ImU32(255.0f * a) << 24), S.said.c_str());
    }
}

}  // namespace vibe
