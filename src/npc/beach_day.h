#pragma once
// THE DAY ON THE BEACH: who is there at which hour (npc.cpp populate, npc_people.cpp "THE BEACH";
// the place itself: engine/beach.h, assets/beach/beach.nav; the hour is the game's clock, World::set_time_of_day). Everybody has hours of his
// own, from a hash of his number - so the sand fills through the morning, is fullest from noon to
// four, empties toward seven, and the bar keeps its evening guests until it closes.
// Pure: tests/test_beach.cpp, tag [beach].
#include <algorithm>
#include <cstdint>

namespace vibe::npc::beachday {

enum Who : int { Nobody = 0, Day = 1, Evening = 2, Barman = 3, Lifeguard = 4 };
constexpr int kDayGuests = 26, kEveningGuests = 8;
constexpr float kBarOpens = 9.5f, kBarCloses = 23.75f;        // the bartender's hours
constexpr float kGuardFrom = 9.0f, kGuardTo = 19.0f;          // the lifeguard's
struct Hours { float from, to; };
inline float hash01(uint32_t k, uint32_t salt) {
    uint32_t h = (k + 1u) * 2654435761u ^ (salt * 0x9E3779B9u + 0x7F4A7C15u);
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return float(h >> 8) * (1.0f / 16777216.0f);
}
inline Hours hours_of(Who who, uint32_t k) {
    const float a = hash01(k, 1u), b = hash01(k, 2u);
    switch (who) {
    case Day:       return { 8.75f + 3.5f * a * a, 16.25f + 3.25f * b };          // most are there by eleven; the last leave at half past seven
    case Evening:   return { 16.5f + 2.5f * a, 21.5f + 2.0f * b };                // the bar's evening: gone by half past eleven
    case Barman:    return { kBarOpens, kBarCloses };
    case Lifeguard: return { kGuardFrom, kGuardTo };
    default:        return { 0.0f, 0.0f };
    }
}
// Does he come at all today? `fair` 1 = a fine day, 0 = rain or a storm: then one day guest in
// four comes, and half of the evening's; who works there comes anyway.
inline bool comes(Who who, uint32_t k, float fair) {
    const float f = std::clamp(fair, 0.0f, 1.0f), h = hash01(k, 3u);
    if (who == Day) return h < 0.25f + 0.75f * f;
    if (who == Evening) return h < 0.5f + 0.5f * f;
    return who == Barman || who == Lifeguard;
}
inline bool present(Who who, uint32_t k, float hours, float fair) {
    if (!comes(who, k, fair)) return false;
    const Hours h = hours_of(who, k);
    return hours >= h.from && hours < h.to;
}

}  // namespace vibe::npc::beachday
