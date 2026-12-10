// The in-game HUD: health (bottom left), cash (top right), the weapon bar (bottom centre), the
// air strike's state under the crosshair, frame rate + clock + weather (top left).
// Drawn with ImGui draw lists in the HUD fonts loaded by init_imgui
// (ui_setup.cpp: font_hud_ / font_hud_big_, Bahnschrift from Windows).
// The look (colours, panels, text shadow) is ui/hud_style.h, shared by every HUD drawer.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/fsr3.h"
#include "engine/vk_engine/hud_mode.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "game/minigame.h"
#include "game/wanted.h"
#include "engine/net/net.h"
#include "npc/npc.h"

#include <imgui.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace vibe {

long long& player_cash();      // (race_game.cpp: the one wallet)
void wanted_local(int& stars, bool& searching, uint32_t self, bool authority);      // (wanted_world.cpp)

namespace {
// What the HUD remembers between frames (one local player).
struct GameHudMemo {
    float shown_hp = -1.0f;        // the health bar's trailing part: eases down to the health after a blow
    float hit_t = -100.0f;         // when health last dropped
    int sel = -1;                  // the weapon bar's choice last frame (weapon, holstered, light)
    float sel_t = -100.0f;         // when it last changed: the bar shows for kBarShow s, then fades
    long long cash = 0;            // the wallet last frame
    bool cash_known = false;
    long long delta = 0;           // the last change of the wallet, shown under it as it fades
    float delta_t = -100.0f;
};
GameHudMemo& memo() { static GameHudMemo m; return m; }
// THE NOTICE (2026-12-09): one short line under the crosshair for a few seconds ("POLICE VEHICLE - LOCKED", a car
// towed) - hud_notice from anywhere on the main thread; the newest replaces the one shown.
struct Notice { std::string text; float until = -1.0f; };
Notice& notice() { static Notice n; return n; }
constexpr float kBarShow = 3.0f, kBarFade = 0.6f, kDeltaShow = 2.2f;
}  // namespace

void hud_notice(const char* text, float seconds) {
    notice().text = text ? text : "";
    notice().until = static_cast<float>(glfwGetTime()) + seconds;
}

void VulkanEngine::draw_game_hud() {
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const float s = hud::scale(H);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    ImFont* fb = font_hud_big_ ? font_hud_big_ : ImGui::GetFont();
    const float now = static_cast<float>(glfwGetTime());
    GameHudMemo& m = memo();

    const ImU32 kDim    = IM_COL32(190, 196, 205, 220);
    auto size_of = [&](ImFont* f, float px, const char* t) { return f->CalcTextSizeA(px, 1e9f, 0.0f, t); };
    auto text = [&](ImFont* f, float px, ImVec2 p, ImU32 col, const char* t) { hud::text(dl, f, px, p, col, t); };
    // Letter-spaced small caps label (the frame rate's block).
    auto label = [&](ImVec2 p, ImU32 col, const char* t) { hud::spaced(dl, fs, 17.0f * s, p, col, t); };

    const HudSet hs = hud_set();   // which panels this view shows (hud_mode.h)

    // ---------------- health (bottom left): a small panel, the number, a thin bar ----------------
    if (hs.health) {
        const float hp = glm::clamp(mp_->health, 0.0f, 100.0f);
        if (m.shown_hp < 0.0f || hp > m.shown_hp) m.shown_hp = hp;
        if (hp < m.shown_hp - 0.01f && now - m.hit_t > 0.45f) m.shown_hp = std::max(hp, m.shown_hp - io.DeltaTime * 60.0f);   // (the lost part runs out after a beat)
        static float last_hp = hp;
        if (hp < last_hp - 0.01f) m.hit_t = now;
        last_hp = hp;
        const float x0 = hud::kHealthLeft * s, y1 = H - hud::kHealthBottom * s, y0 = y1 - hud::kHealthH * s, x1 = x0 + 250.0f * s;
        const bool low = hp <= 30.0f;
        const float hit = glm::clamp(1.0f - (now - m.hit_t) / 0.6f, 0.0f, 1.0f);
        hud::panel(dl, ImVec2(x0, y0), ImVec2(x1, y1), s);
        if (hit > 0.0f) dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), hud::fade(hud::kBad, hit), 6.0f * s, 0, 1.5f * s);
        const float pulse = low ? 0.6f + 0.4f * std::sin(now * 6.0f) : 1.0f;
        const ImU32 hc = low ? hud::fade(hud::kBad, pulse) : hud::kText;
        // a small heart
        const float cy = 0.5f * (y0 + y1), cx = x0 + 24.0f * s, r = 4.3f * s;
        const ImU32 cc = low ? hud::fade(hud::kBad, pulse) : hud::kSoft;
        dl->AddCircleFilled(ImVec2(cx - 0.8f * r, cy - 0.45f * r), r, cc, 16);
        dl->AddCircleFilled(ImVec2(cx + 0.8f * r, cy - 0.45f * r), r, cc, 16);
        dl->AddTriangleFilled(ImVec2(cx - 1.72f * r, cy - 0.1f * r), ImVec2(cx + 1.72f * r, cy - 0.1f * r), ImVec2(cx, cy + 1.75f * r), cc);
        char num[16];
        std::snprintf(num, sizeof(num), "%d", int(std::ceil(hp)));
        const ImVec2 ns = size_of(fb, 38.0f * s, num);
        text(fb, 38.0f * s, ImVec2(x0 + 44.0f * s, cy - 0.5f * ns.y), hc, num);
        // the bar: a hairline track, the health in white (red when low), the part just lost in red
        const float bx0 = x0 + 118.0f * s, bx1 = x1 - 18.0f * s, bh = 4.0f * s;
        const float f = hp / 100.0f, fl = m.shown_hp / 100.0f;
        dl->AddRectFilled(ImVec2(bx0, cy - 0.5f * bh), ImVec2(bx1, cy + 0.5f * bh), hud::kLine, 2.0f * s);
        if (fl > f) dl->AddRectFilled(ImVec2(bx0 + (bx1 - bx0) * f, cy - 0.5f * bh), ImVec2(bx0 + (bx1 - bx0) * fl, cy + 0.5f * bh), hud::fade(hud::kBad, 0.85f), 2.0f * s);
        if (f > 0.0f) dl->AddRectFilled(ImVec2(bx0, cy - 0.5f * bh), ImVec2(bx0 + (bx1 - bx0) * f, cy + 0.5f * bh), low ? hc : hud::kText, 2.0f * s);
    }

    // ---------------- cash (top right): the amount alone; a change shows as +$15 / -$3 under it ----------------
    if (hs.cash) {
        const long long cash = player_cash();
        if (!m.cash_known) { m.cash = cash; m.cash_known = true; }
        if (cash != m.cash) { m.delta = (now - m.delta_t < kDeltaShow ? m.delta : 0) + (cash - m.cash); m.delta_t = now; m.cash = cash; }
        const float since = now - m.delta_t;
        const std::string t = game::minigame::cash_text(cash);
        const float px = 30.0f * s;
        const ImVec2 ts = size_of(fb, px, t.c_str());
        const float x1 = W - 34.0f * s, y = 28.0f * s;
        // the amount: tinted for a moment after a change, and a small lift
        const float tick = glm::clamp(1.0f - since / 0.7f, 0.0f, 1.0f);
        const ImU32 tint = m.delta >= 0 ? hud::kGood : hud::kBad;
        const ImU32 col = hud::mix(hud::kText, tint, 0.65f * tick);
        text(fb, px, ImVec2(x1 - ts.x, y - 3.0f * s * tick), col, t.c_str());
        if (since < kDeltaShow && m.delta != 0) {
            const float a = glm::clamp((kDeltaShow - since) / 0.6f, 0.0f, 1.0f);
            const std::string d = (m.delta > 0 ? "+" : "") + game::minigame::cash_text(m.delta);
            const float dpx = 20.0f * s;
            const ImVec2 ds = size_of(fs, dpx, d.c_str());
            hud::text(dl, fs, dpx, ImVec2(x1 - ds.x, y + ts.y + 2.0f * s + 10.0f * s * glm::clamp(since / 0.3f, 0.0f, 1.0f) - 10.0f * s), tint, d.c_str(), a);
        }
    }

    // ---------------- WANTED (top right, under the cash): five stars, the level's filled; they flash while the police
    //                  search (nobody sees the player) - wanted_world.cpp, game/wanted.h ----------------
    if (hs.cash) {
        int stars = 0; bool searching = false;
        wanted_local(stars, searching, net_ ? net_->id() : 0u, !npc_ || !npc_->replica());
        static int shown = 0; static float up_t = -100.0f;
        if (stars > shown) up_t = now;
        shown = stars;
        if (stars > 0) {
            const float r = 11.0f * s, gap = 4.0f * s, x1 = W - 34.0f * s, cy = 28.0f * s + 30.0f * s + 26.0f * s;
            const float flash = searching ? 0.35f + 0.65f * (0.5f + 0.5f * std::cos(now * 6.5f)) : 1.0f;
            const float pop = glm::clamp(1.0f - (now - up_t) / 0.5f, 0.0f, 1.0f);      // (a new star: a moment larger)
            for (int i = 0; i < game::wanted::kMaxStars; ++i) {
                const bool on = i < stars;
                const float cx = x1 - r - float(game::wanted::kMaxStars - 1 - i) * (2.0f * r + gap);
                const float rr = r * (on && i == stars - 1 ? 1.0f + 0.35f * pop : 1.0f);
                ImVec2 p[10];
                for (int k = 0; k < 10; ++k) {
                    const float a = -1.5707963f + float(k) * 0.62831853f, q = (k & 1) ? rr * 0.45f : rr;
                    p[k] = ImVec2(cx + std::cos(a) * q, cy + std::sin(a) * q);
                }
                if (on) {
                    const ImU32 fill = hud::fade(IM_COL32(255, 214, 90, 255), flash), shadow = hud::fade(IM_COL32(0, 0, 0, 120), flash);
                    for (int k = 0; k < 10; ++k) dl->AddTriangleFilled(ImVec2(cx + 1.5f * s, cy + 1.5f * s), ImVec2(p[k].x + 1.5f * s, p[k].y + 1.5f * s), ImVec2(p[(k + 1) % 10].x + 1.5f * s, p[(k + 1) % 10].y + 1.5f * s), shadow);
                    for (int k = 0; k < 10; ++k) dl->AddTriangleFilled(ImVec2(cx, cy), p[k], p[(k + 1) % 10], fill);
                } else {
                    dl->AddPolyline(p, 10, hud::fade(IM_COL32(210, 216, 225, 150), 0.8f), ImDrawFlags_Closed, 1.3f * s);
                }
            }
        }
    }

    // ---------------- weapon bar (bottom centre) ----------------
    // Five small tiles with the weapon's icon and its key; the one in the hand is lit white with its
    // name over it. Shown for a few seconds after a change, then it fades away; a switch brings it back.
    // Order = the wheel's ring (laser - tablet - rifle - empty hands, game/weapon_select.h), then the light.
    // (Every weapon has unlimited charge today: no count. A limited one would show its count on its tile.)
    if (hs.weapon) {
        const int sel = (flashlight_on_ ? 100 : 0) + (holstered_ ? 10 : 0) + weapon_;
        if (sel != m.sel) { m.sel = sel; m.sel_t = now; }
        static const bool keep = std::getenv("VIBE_TEST_HUD_BAR") != nullptr;      // VIBE_TEST_HUD_BAR=1: the weapon bar never fades (pictures)
        const float ba = keep ? 1.0f : glm::clamp(1.0f - (now - m.sel_t - kBarShow) / kBarFade, 0.0f, 1.0f);
        if (ba > 0.0f) {
            struct Slot { const char* key; const char* name; bool on; int cell; };   // cell: the icon's column in the atlas
            const bool held = !flashlight_on_ && !holstered_;
            const Slot slots[5] = { { "1", "LASER", held && weapon_ == 0, 0 }, { "2", "AIRSTRIKE", held && weapon_ == 1, 1 },
                                    { "3", "RIFLE", held && weapon_ == 2, 2 }, { "0", "HANDS", !flashlight_on_ && holstered_, 4 },
                                    { "F", "LIGHT", flashlight_on_, 3 } };
            const float tile = 56.0f * s, big = 64.0f * s, gap = 8.0f * s;
            float total = -gap;
            for (const Slot& sl : slots) total += (sl.on ? big : tile) + gap;
            float x = (W - total) * 0.5f;
            const float bottom = H - 30.0f * s;
            const ImTextureID tex = static_cast<ImTextureID>(hud_icons_id_);
            for (int i = 0; i < 5; ++i) {
                const Slot& sl = slots[i];
                const float sz = sl.on ? big : tile;
                const ImVec2 p0(x, bottom - sz), p1(x + sz, bottom);
                dl->AddRectFilled(p0, p1, hud::fade(sl.on ? IM_COL32(12, 14, 18, 175) : IM_COL32(12, 14, 18, 120), ba), 6.0f * s);
                dl->AddRect(p0, p1, hud::fade(sl.on ? IM_COL32(255, 255, 255, 210) : hud::kLine, ba), 6.0f * s, 0, (sl.on ? 1.5f : 1.0f) * s);
                const float pad = sz * 0.17f, drop = sz * 0.06f;      // (the icon a little low: the key stands in the corner above it)
                if (hud_icons_id_) {
                    const float cells = 5.0f;   // (the atlas: one 256 px cell per slot, tools/hud/make_hands_icon.ps1)
                    const ImVec2 uv0(float(sl.cell) / cells, 0.0f), uv1(float(sl.cell + 1) / cells, 1.0f);
                    dl->AddImage(tex, ImVec2(p0.x + pad + 1.5f * s, p0.y + pad + drop + 1.5f * s), ImVec2(p1.x - pad + 1.5f * s, p1.y - pad + drop + 1.5f * s),
                                 uv0, uv1, hud::fade(IM_COL32(0, 0, 0, 110), ba));                                    // drop shadow
                    dl->AddImage(tex, ImVec2(p0.x + pad, p0.y + pad + drop), ImVec2(p1.x - pad, p1.y - pad + drop), uv0, uv1,
                                 hud::fade(sl.on ? hud::kText : IM_COL32(210, 216, 225, 130), ba));
                } else {
                    const ImVec2 ns = size_of(fs, 13.0f * s, sl.name);
                    hud::text(dl, fs, 13.0f * s, ImVec2(p0.x + (sz - ns.x) * 0.5f, p0.y + sz * 0.42f), sl.on ? hud::kText : hud::kMute, sl.name, ba);
                }
                // the key, small in the corner
                hud::text(dl, fs, 14.0f * s, ImVec2(p0.x + 5.0f * s, p0.y + 2.0f * s), sl.on ? hud::kText : hud::kMute, sl.key, ba);
                // the light's level on its tile
                if (sl.on && flashlight_on_) {
                    char lv[8]; std::snprintf(lv, sizeof(lv), "%d/4", std::clamp(flash_level_, 0, 3) + 1);
                    const ImVec2 ls = size_of(fs, 13.0f * s, lv);
                    hud::text(dl, fs, 13.0f * s, ImVec2(p1.x - ls.x - 5.0f * s, p1.y - ls.y - 2.0f * s), hud::kSoft, lv, ba);
                }
                // name of the weapon in the hand, above its tile
                if (sl.on) {
                    const float lw = hud::spaced_w(fs, 16.0f * s, sl.name);
                    hud::spaced(dl, fs, 16.0f * s, ImVec2(p0.x + (sz - lw) * 0.5f, p0.y - 24.0f * s), hud::kText, sl.name, ba);
                }
                x += sz + gap;
            }
        }
    }

    // ---------------- the air strike's state, under the crosshair ----------------
    if (hs.weapon && !flashlight_on_) {
        const char* sub = nullptr; ImU32 sub_col = hud::kSoft;
        if (tablet_in_hand()) {
            switch (airstrike_.phase) {
            case 0:  sub = airstrike_.aim_valid ? "CLICK TO MARK" : "AIM AT THE GROUND"; break;
            case 1:  sub = "STRIKE INBOUND"; sub_col = hud::kText; break;
            case 2:  sub = "BOMB AWAY"; sub_col = hud::kBad; break;
            default: sub = "STAND BY"; break;
            }
        } else if (airstrike_.phase == 1) { sub = "STRIKE INBOUND"; sub_col = hud::kText; }
        else if (airstrike_.phase == 2) { sub = "BOMB AWAY"; sub_col = hud::kBad; }
        if (sub) {
            const float lw = hud::spaced_w(fs, 15.0f * s, sub);
            hud::spaced(dl, fs, 15.0f * s, ImVec2(0.5f * (W - lw), 0.5f * H + 40.0f * s), sub_col, sub);
        }
    }

    // ---------------- the notice (hud_notice), lower under the crosshair; fades out in its last half second ----------------
    if (const Notice& n = notice(); !n.text.empty() && now < n.until) {
        const float a = glm::clamp((n.until - now) / 0.5f, 0.0f, 1.0f);
        const float lw = hud::spaced_w(fs, 17.0f * s, n.text.c_str());
        hud::spaced(dl, fs, 17.0f * s, ImVec2(0.5f * (W - lw), 0.5f * H + 72.0f * s), hud::fade(hud::kText, a), n.text.c_str());
    }

    // ---------------- frame rate, clock, weather (top left) ----------------
    if (hs.status) {
        const float x0 = 34.0f * s, y0 = 26.0f * s;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.0f", ema_fps_);
        const ImU32 fc = ema_fps_ >= 55.0f ? IM_COL32(170, 235, 90, 255) : (ema_fps_ >= 30.0f ? IM_COL32(255, 200, 70, 255) : IM_COL32(255, 80, 60, 255));
        text(fb, 40.0f * s, ImVec2(x0, y0), fc, buf);
        const float nw = size_of(fb, 40.0f * s, buf).x;
        label(ImVec2(x0 + nw + 8.0f * s, y0 + 6.0f * s), kDim, "FPS");
        std::snprintf(buf, sizeof(buf), "%.1f MS", last_frame_dt_ * 1000.0f);
        label(ImVec2(x0 + nw + 8.0f * s, y0 + 24.0f * s), IM_COL32(150, 156, 166, 210), buf);
        float y = y0 + 50.0f * s;
        const bool fsr_fg = fsr3_->swapchain_active && rt_.fg_enabled && !fg_runtime_disabled_;      // (FSR 3's: the measured ratio, fsr3.cpp fsr3_fg_ratio_tick)
        if (dlss_fg_active() || fsr_fg) {
            const float ratio = fsr_fg ? (fg_present_ratio_ > 0.5f ? fg_present_ratio_ : 2.0f)
                                       : dlssg_present_ratio_ > 0.5f ? dlssg_present_ratio_ : float(dlssg_frames_sent_ + 1);
            std::snprintf(buf, sizeof(buf), "%.0f SHOWN  (FRAME GEN %.1fX)", ema_fps_ * ratio, ratio);
            label(ImVec2(x0, y), IM_COL32(120, 200, 255, 230), buf);
            y += 22.0f * s;
        }
        if (rt_.day_night_enabled || rt_.weather_enabled) {
            char w[40] = "";
            if (rt_.weather_enabled) { std::snprintf(w, sizeof(w), "%s", weather_name()); for (char* c = w; *c; ++c) *c = char(std::toupper(static_cast<unsigned char>(*c))); }
            if (rt_.day_night_enabled) {
                const int hh = int(rt_.time_of_day) % 24, mm = int((rt_.time_of_day - std::floor(rt_.time_of_day)) * 60.0f);
                std::snprintf(buf, sizeof(buf), "%02d:%02d   %s", hh, mm, w);
            } else std::snprintf(buf, sizeof(buf), "%s", w);
            label(ImVec2(x0, y), kDim, buf);
        }
    }
}

}  // namespace vibe
