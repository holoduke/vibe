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
// THE GUESTS' CARS (npc/beach_cars.h, npc_beach.cpp): the first kDayCars x kCarSeats day guests and the first
// kEveningCars x kCarSeats evening guests come by car, three to a car; the others live in the quarter and walk.
// Who shares a car shares its hours: their key (hours_of's k) is kCarKey + the car's number.
constexpr int kDayCars = 4, kEveningCars = 2, kCars = kDayCars + kEveningCars, kCarSeats = 3;
constexpr uint32_t kCarKey = 1000u;
// The car guest number i of his kind comes in (0 .. kCars - 1), -1 = on foot; `cars`: how many cars there are bays for.
inline int car_of(int who, int i, int cars = kCars) {
    int c = -1;
    if (who == 1 && i >= 0 && i < kDayCars * kCarSeats) c = i / kCarSeats;                               // (Day)
    if (who == 2 && i >= 0 && i < kEveningCars * kCarSeats) c = kDayCars + i / kCarSeats;                // (Evening)
    return c >= 0 && c < cars ? c : -1;
}
inline int car_who(int car) { return car < kDayCars ? 1 : 2; }       // (whose car: the day's guests' or the evening's)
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
