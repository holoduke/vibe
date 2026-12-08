#pragma once
// THE MAP'S RULES (2026-12-07, the owner: "add a minimap. also an interactive map with M. make that really nice. with
// panning, zooming and POIs"). No engine types: tests/test_world_map.cpp ([map]). The engine's side - the picture
// baked from the world's data, the minimap in the HUD, the full map on M - is vk_engine/ui/ui_map.cpp.
//
//   View         where the full map looks: its middle (world x, z) and its scale (metres a screen pixel);
//                pan, zoom about a point that stays under the cursor, clamped to the map's bounds
//   minimap_mpp  how far the minimap reaches: close on foot, wider with speed in a car, widest flying
//   Poi          what a point of interest is (fuel, beach bar, dirt track ...) and the level's places that are one
//   RoadClass    a road's look by its width class (engine/highway.h kDirtK ...)
//   land_colour  the map picture's colour of one cell: height tint, soft relief light from the north-west, woods,
//                sand by the water, the water's depth
//   declutter    labels that would overlap are left out, the most important kept
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

namespace vibe::game::worldmap {

// ---- the full map's view ------------------------------------------------------------------------
struct View {
    glm::vec2 centre{0.0f};     // world x, z in the middle of the screen
    float mpp = 4.0f;           // metres a screen pixel
};
constexpr float kMinMpp = 0.25f;     // closest: a quarter metre a pixel (a car is 16 px long)
constexpr float kMaxMpp = 64.0f;     // farthest possible (the world's bounds set the real limit: max_mpp below)

// Screen pixels (relative to the map's middle on screen) <-> world x, z. North (-z) is up, east (+x) right.
inline glm::vec2 to_screen(const View& v, glm::vec2 w) { return (w - v.centre) / v.mpp; }
inline glm::vec2 to_world(const View& v, glm::vec2 px) { return v.centre + px * v.mpp; }

// Zoom by `factor` (> 1: out) about the screen point `px` (relative to the middle): the world point under it stays.
inline void zoom_about(View& v, glm::vec2 px, float factor, float lo = kMinMpp, float hi = kMaxMpp) {
    const glm::vec2 w = to_world(v, px);
    v.mpp = std::clamp(v.mpp * factor, lo, hi);
    v.centre = w - px * v.mpp;
}

// The middle kept within the map's bounds (min x, min z, max x, max z): the picture never slides off the screen.
inline void clamp_view(View& v, glm::vec4 bounds) {
    v.centre.x = std::clamp(v.centre.x, bounds.x, std::max(bounds.x, bounds.z));
    v.centre.y = std::clamp(v.centre.y, bounds.y, std::max(bounds.y, bounds.w));
}
// The whole SCREEN kept within the bounds (2026-12-08, the owner: "show much more of the world ... don't allow of
// course to pan further"): `half_px` is half the screen in pixels; the view's edges stop at the world's edges. Where
// the bounds are narrower than the screen (cannot happen at max_mpp's limit) the view sits in their middle.
inline void clamp_view(View& v, glm::vec4 bounds, glm::vec2 half_px) {
    const glm::vec2 h = half_px * v.mpp;
    auto axis = [](float c, float lo, float hi, float half) {
        if (hi - lo <= 2.0f * half) return 0.5f * (lo + hi);
        return std::clamp(c, lo + half, hi - half);
    };
    v.centre.x = axis(v.centre.x, bounds.x, bounds.z, h.x);
    v.centre.y = axis(v.centre.y, bounds.y, bounds.w, h.y);
}
// The farthest zoom for a screen of w x h pixels: the world's bounds still fill the whole screen (no edge of the
// world, no empty sea beyond it, is ever in sight), within [lo, kMaxMpp].
inline float max_mpp(glm::vec4 bounds, float w, float h, float lo = 2.0f) {
    const float m = std::min((bounds.z - bounds.x) / std::max(w, 1.0f), (bounds.w - bounds.y) / std::max(h, 1.0f));
    return std::clamp(m, lo, kMaxMpp);
}

// Smooth zoom: the shown scale moves to the wanted one in log space (no overshoot), `rate` per second.
inline float ease_mpp(float shown, float want, float dt, float rate = 14.0f) {
    const float k = 1.0f - std::exp(-rate * std::max(dt, 0.0f));
    return std::exp(std::log(shown) + (std::log(want) - std::log(shown)) * k);
}

// ---- the minimap's reach --------------------------------------------------------------------------
enum class Moving { Foot, Car, Air };
// Metres from the minimap's middle to its edge: 110 m on foot; in a car from 180 m standing to 520 m at 40 m/s;
// flying from 900 m to 2400 m at 200 m/s.
inline float minimap_reach(Moving m, float speed) {
    speed = std::max(speed, 0.0f);
    switch (m) {
    case Moving::Foot: return 110.0f;
    case Moving::Car:  return 180.0f + 340.0f * std::clamp(speed / 40.0f, 0.0f, 1.0f);
    case Moving::Air:  return 900.0f + 1500.0f * std::clamp(speed / 200.0f, 0.0f, 1.0f);
    }
    return 110.0f;
}
// The shown reach follows the wanted one slowly (a speed's flicker does not breathe the map).
inline float ease_reach(float shown, float want, float dt) {
    const float k = 1.0f - std::exp(-1.6f * std::max(dt, 0.0f));
    return shown + (want - shown) * k;
}

// ---- points of interest ---------------------------------------------------------------------------
enum class Poi : int { Castle, Fuel, BeachBar, DirtTrack, Power, Launch, Airfield, Hospital, Quarry, Town, Depot, Tower,
                       Parking, Travel, Mission, Waypoint, Count };
struct PoiInfo { Poi kind; const char* name; int rank; };      // rank: 0 most important (kept first among labels)
inline const char* poi_legend(Poi k) {
    static const char* const n[] = { "Castle", "Fuel", "Beach bar", "Dirt track", "Power station", "Launch site", "Airfield",
                                     "Hospital", "Quarry", "Town", "Works depot", "Tower", "Car park", "Travel spot",
                                     "Mission", "Waypoint" };
    const int i = int(k);
    return i >= 0 && i < int(Poi::Count) ? n[i] : "";
}
// The level's places (assets/world/home.places ids) that are a point of interest. Others (pavings, terraces, the
// plots under a model) are not: false.
inline bool poi_for_place(std::string_view id, PoiInfo& out) {
    struct Row { const char* id; Poi kind; const char* name; int rank; };
    static const Row k[] = {
        { "castle", Poi::Castle, "Castle", 0 },
        { "service_station", Poi::Fuel, "Service station", 1 },
        { "beach", Poi::BeachBar, "Beach bar", 1 },
        { "race_track", Poi::DirtTrack, "Dirt track", 1 },
        { "power_station", Poi::Power, "Power station", 0 },
        { "launch_site", Poi::Launch, "Launch site", 0 },
        { "airfield", Poi::Airfield, "Airfield", 0 },
        { "hospital", Poi::Hospital, "Hospital", 2 },
        { "quarry", Poi::Quarry, "Quarry", 1 },
        { "shoreside", Poi::Town, "Shoreside", 0 },
        { "works_depot", Poi::Depot, "Works depot", 2 },
        { "tower", Poi::Tower, "The tower", 1 },
        { "castle_car_park", Poi::Parking, "Car park", 3 },
    };
    for (const Row& r : k) if (id == r.id) { out = { r.kind, r.name, r.rank }; return true; }
    return false;
}

// ---- roads ----------------------------------------------------------------------------------------
enum class RoadClass : int { Highway, Ramp, Lane, Dirt, Track, RaceTrack };
// By the line's width class (engine/highway.h: 1 a highway, 0.364 the castle lane, kDirtK 0.47, kCutK 0.33,
// kTrackK 0.92 the race track) and whether it is a ramp.
inline RoadClass road_class(float width, bool ramp, bool race_track) {
    if (race_track) return RoadClass::RaceTrack;
    if (ramp) return RoadClass::Ramp;
    if (std::abs(width - 0.33f) < 0.02f) return RoadClass::Track;
    if (std::abs(width - 0.47f) < 0.02f) return RoadClass::Dirt;
    if (width < 0.8f) return RoadClass::Lane;
    return RoadClass::Highway;
}
// The road's drawn width in screen pixels at `mpp` metres a pixel: its real width, but never thinner than a line
// that reads (`min_px`) nor wider than `max_px`.
inline float road_px(float width_m, float mpp, float min_px, float max_px) {
    return std::clamp(width_m / std::max(mpp, 1e-3f), min_px, max_px);
}

// ---- the picture ----------------------------------------------------------------------------------
// One cell's colour (0..1 rgb). h: ground height; sx, sz: its slope (dh/dx, dh/dz); sea: the sea's level; woods: 0..1;
// river: in a river's water; a light from the north-west, soft (the "clean map" look: pale lowlands, warm hills,
// grey heights, woods a darker green over the relief, the water a calm blue that deepens off shore).
inline glm::vec3 land_colour(float h, float sx, float sz, float sea, float woods, bool river) {
    const float above = h - sea;
    if (above < 0.0f || river) {
        const float deep = river ? 0.15f : std::clamp(-above / 25.0f, 0.0f, 1.0f);
        const glm::vec3 shallow(0.55f, 0.74f, 0.82f), deepc(0.22f, 0.40f, 0.58f);
        return glm::mix(shallow, deepc, std::sqrt(deep));
    }
    // height tint
    const float t = std::clamp(above / 160.0f, 0.0f, 1.0f);
    const glm::vec3 c0(0.80f, 0.85f, 0.70f), c1(0.84f, 0.83f, 0.66f), c2(0.79f, 0.73f, 0.60f), c3(0.80f, 0.79f, 0.77f);
    glm::vec3 c = t < 0.35f ? glm::mix(c0, c1, t / 0.35f) : t < 0.7f ? glm::mix(c1, c2, (t - 0.35f) / 0.35f) : glm::mix(c2, c3, (t - 0.7f) / 0.3f);
    // sand along the water
    c = glm::mix(glm::vec3(0.93f, 0.89f, 0.74f), c, std::clamp(above / 1.8f, 0.0f, 1.0f));
    // woods
    c = glm::mix(c, glm::vec3(0.55f, 0.68f, 0.48f), 0.75f * std::clamp(woods, 0.0f, 1.0f));
    // relief: the slope's light from the north-west (x -, z -), soft
    const glm::vec3 n = glm::normalize(glm::vec3(-sx * 1.6f, 1.0f, -sz * 1.6f));
    const glm::vec3 L = glm::normalize(glm::vec3(-0.6f, 0.75f, -0.6f));
    const float lit = glm::dot(n, L) / glm::dot(glm::vec3(0, 1, 0), L);       // 1 on the flat
    c *= std::clamp(0.62f + 0.38f * lit, 0.45f, 1.18f);
    return glm::clamp(c, glm::vec3(0.0f), glm::vec3(1.0f));
}

// The map's bounds: the box round the given points, `margin` metres wider on every side, made square.
inline glm::vec4 bounds_of(const std::vector<glm::vec2>& pts, float margin) {
    if (pts.empty()) return glm::vec4(-1000.0f, -1000.0f, 1000.0f, 1000.0f);
    glm::vec2 lo(1e9f), hi(-1e9f);
    for (const glm::vec2& p : pts) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
    lo -= margin; hi += margin;
    const glm::vec2 mid = 0.5f * (lo + hi);
    const float half = 0.5f * std::max(hi.x - lo.x, hi.y - lo.y);
    return glm::vec4(mid.x - half, mid.y - half, mid.x + half, mid.y + half);
}
// THE WORLD the full map shows (2026-12-08): the content's box (bounds_of: roads, places, spots) and `reach` metres
// of country and sea round it on every side - the land goes on by the formula, the sea beyond the coast; this is
// what one can see from the content and fly over in a few minutes. Square, as bounds_of. The overview picture
// covers it, the view is clamped to it.
constexpr float kWorldReach = 12000.0f;
inline glm::vec4 world_bounds(glm::vec4 content, float reach = kWorldReach) {
    return glm::vec4(content.x - reach, content.y - reach, content.z + reach, content.w + reach);
}

// ---- labels ---------------------------------------------------------------------------------------
struct Label { glm::vec2 lo, hi; int rank = 0; bool keep = false; };
// Keeps the labels that do not overlap one kept before, the lower ranks first (in the list's order within a rank).
inline void declutter(std::vector<Label>& L, float pad = 2.0f) {
    std::vector<size_t> order(L.size());
    for (size_t i = 0; i < L.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return L[a].rank < L[b].rank; });
    std::vector<size_t> kept;
    for (size_t i : order) {
        bool free = true;
        for (size_t k : kept)
            if (L[i].lo.x < L[k].hi.x + pad && L[i].hi.x + pad > L[k].lo.x && L[i].lo.y < L[k].hi.y + pad && L[i].hi.y + pad > L[k].lo.y) { free = false; break; }
        L[i].keep = free;
        if (free) kept.push_back(i);
    }
}

// The waypoint is reached (and cleared) within this many metres.
constexpr float kWaypointReached = 14.0f;

// A point on the minimap's round edge for something beyond it: the direction from the middle, clamped to radius r.
inline glm::vec2 edge_point(glm::vec2 rel_px, float r) {
    const float d = glm::length(rel_px);
    return d <= r || d < 1e-6f ? rel_px : rel_px * (r / d);
}

}  // namespace vibe::game::worldmap
