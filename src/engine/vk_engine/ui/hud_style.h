// hud_style.h - the one look of the in-game HUD (2026-12-07): its colours and the few shapes every
// HUD drawer uses (text with a soft shadow, a translucent panel, a key prompt, a message line).
//
// The look: white and soft grey text on subtle dark translucent panels (or none where the shadow
// reads), hairlines, and colour only where it MEANS something - red for low health / damage /
// failure, green for a gain / success, the mission's yellow and the waypoint's pink as on the map.
// No amber chrome. Every size is a share of the picture's height (`scale`): 1280x720 and 4K are
// the same layout. A new HUD element takes its colours and shapes from here, not its own.
#pragma once

#include <imgui.h>

#include <algorithm>

namespace vibe::hud {

constexpr ImU32 kText   = IM_COL32(244, 246, 248, 255);   // what is read first
constexpr ImU32 kSoft   = IM_COL32(204, 209, 216, 235);   // what is read second
constexpr ImU32 kMute   = IM_COL32(158, 164, 174, 215);   // labels, hints
constexpr ImU32 kPanel  = IM_COL32(12, 14, 18, 140);      // the translucent ground under text
constexpr ImU32 kLine   = IM_COL32(255, 255, 255, 40);    // hairlines, empty tracks
constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 150);
constexpr ImU32 kBad    = IM_COL32(240, 86, 74, 255);     // low health, damage, failure, "not enough"
constexpr ImU32 kGood   = IM_COL32(112, 224, 152, 255);   // money in, success, GO
constexpr ImU32 kMission = IM_COL32(255, 212, 90, 255);   // the mission marker (map, minimap, the label over its circle)
constexpr ImU32 kWaypoint = IM_COL32(236, 52, 140, 255);  // the waypoint (the map's colour)

inline float scale(float H) { return std::clamp(H / 1080.0f, 0.6f, 2.5f); }

// The colour with its alpha times a (0..1).
inline ImU32 fade(ImU32 c, float a) {
    const int al = int(float((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a, 0.0f, 1.0f) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | (ImU32(al) << IM_COL32_A_SHIFT);
}

// a + (b - a) * t, per channel.
inline ImU32 mix(ImU32 a, ImU32 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    ImU32 r = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        const float x = float((a >> sh) & 0xFF), y = float((b >> sh) & 0xFF);
        r |= ImU32(x + (y - x) * t + 0.5f) << sh;
    }
    return r;
}

// Where the health panel stands (bottom left; the minimap sits over it: ui_map.cpp), at 1080 px.
constexpr float kHealthLeft = 34.0f, kHealthBottom = 34.0f, kHealthH = 54.0f;

inline ImVec2 size(ImFont* f, float px, const char* t) { return f->CalcTextSizeA(px, 1e9f, 0.0f, t); }

// Text with a soft shadow (two offsets: a halo that reads on sky and snow alike).
inline void text(ImDrawList* dl, ImFont* f, float px, ImVec2 p, ImU32 col, const char* t, float a = 1.0f) {
    const float o = std::max(1.0f, 0.05f * px);
    dl->AddText(f, px, ImVec2(p.x + o, p.y + o), fade(IM_COL32(0, 0, 0, 70), a), t);
    dl->AddText(f, px, ImVec2(p.x + 0.5f * o, p.y + 0.5f * o), fade(kShadow, a), t);
    dl->AddText(f, px, p, fade(col, a), t);
}
inline ImVec2 text_c(ImDrawList* dl, ImFont* f, float px, float cx, float y, ImU32 col, const char* t, float a = 1.0f) {
    const ImVec2 ts = size(f, px, t);
    text(dl, f, px, ImVec2(cx - 0.5f * ts.x, y), col, t, a);
    return ts;
}

// Letter-spaced small capitals (labels).
inline float spaced_w(ImFont* f, float px, const char* t) {
    float w = 0.0f; char one[2] = { 0, 0 };
    for (const char* c = t; *c; ++c) { one[0] = *c; w += size(f, px, one).x + 0.12f * px; }
    return w > 0.0f ? w - 0.12f * px : 0.0f;
}
inline void spaced(ImDrawList* dl, ImFont* f, float px, ImVec2 p, ImU32 col, const char* t, float a = 1.0f) {
    char one[2] = { 0, 0 };
    for (const char* c = t; *c; ++c) { one[0] = *c; text(dl, f, px, p, col, one, a); p.x += size(f, px, one).x + 0.12f * px; }
}

// A translucent panel with a hairline edge.
inline void panel(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float s, float a = 1.0f, ImU32 fill = kPanel) {
    dl->AddRectFilled(p0, p1, fade(fill, a), 6.0f * s);
    dl->AddRect(p0, p1, fade(kLine, a), 6.0f * s, 0, std::max(1.0f, 1.0f * s));
}

// "[E]  OPEN": a light key cap with the key in dark, what it does beside it in white. Centred on cx;
// returns the height used.
inline float key_prompt(ImDrawList* dl, ImFont* f, float s, float cx, float y, const char* key, const char* what, float a = 1.0f) {
    const float px = 26.0f * s, kh = 34.0f * s;
    const ImVec2 ks = size(f, px * 0.85f, key), ws = size(f, px, what);
    const float kw = std::max(kh, ks.x + 16.0f * s), gap = 12.0f * s;
    const float x0 = cx - 0.5f * (kw + gap + ws.x);
    dl->AddRectFilled(ImVec2(x0 + 1.0f * s, y + 2.0f * s), ImVec2(x0 + kw + 1.0f * s, y + kh + 2.0f * s), fade(IM_COL32(0, 0, 0, 90), a), 6.0f * s);
    dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + kw, y + kh), fade(IM_COL32(240, 242, 245, 235), a), 6.0f * s);
    dl->AddText(f, px * 0.85f, ImVec2(x0 + 0.5f * (kw - ks.x), y + 0.5f * (kh - ks.y)), fade(IM_COL32(18, 20, 24, 255), a), key);
    text(dl, f, px, ImVec2(x0 + kw + gap, y + 0.5f * (kh - ws.y)), kText, what, a);
    return kh;
}

// A one-line message on a panel, centred on cx ("YOU BOUGHT A COFFEE"). Returns the height used.
inline float message(ImDrawList* dl, ImFont* f, float s, float cx, float y, const char* t, ImU32 col, float a = 1.0f, float px_at_1080 = 24.0f) {
    const float px = px_at_1080 * s;
    const ImVec2 ts = size(f, px, t);
    const float padx = 16.0f * s, pady = 7.0f * s;
    panel(dl, ImVec2(cx - 0.5f * ts.x - padx, y), ImVec2(cx + 0.5f * ts.x + padx, y + ts.y + 2.0f * pady), s, a);
    text(dl, f, px, ImVec2(cx - 0.5f * ts.x, y + pady), col, t, a);
    return ts.y + 2.0f * pady;
}

}  // namespace vibe::hud
