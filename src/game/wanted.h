#pragma once
// WANTED (2026-12-10, the owner: "shooting someone gives 3 stars; police hunt you; armed military personnel shoot you").
//
// The rules of a player's wanted level, without an engine (tests/test_wanted.cpp "[wanted]"). The game's side - who
// saw what, the police sent, the HUD - is vk_engine/people/wanted_world.cpp; the armed people's fire is npc/armed.h.
//
//   STARS        0..5. A crime sets a FLOOR: the level is raised to it at once (never lowered by a lesser crime).
//                Shots fired near people: 1. Shots at or near the police or a soldier, or where one of them sees it: 2
//                (they fire back at once). Somebody hurt (struck by the player's car and left alive): 2.
//                Somebody shot or killed: 3. A police officer or a soldier killed: 4. A kill while the level is 3
//                or more already adds one star (to 5).
//   DECAY        Only while no police (car or officer) and no armed soldier sees the player: after kSearchAfter
//                seconds unseen the HUD shows SEARCHING (the stars flash); every kDecayS seconds unseen one star goes.
//                Being seen again starts both clocks afresh.
//   CLEARED      by the player's death, or an ARREST: an officer within kArrestR of a player on foot who keeps still
//                (slower than kArrestStill) for kArrestS seconds (Arrest below). The fine is kFinePerStar a star.
//   UNITS        how many police cars hunt: one a star (units_for).
//   WHO SHOOTS   officers from kOfficerFireStars, soldiers from kSoldierFireStars (soldiers: any star - shots fired
//                near them is one).
#include <algorithm>
#include <cstdint>

namespace vibe::game::wanted {

constexpr int   kMaxStars = 5;
constexpr float kDecayS = 75.0f;          // seconds out of sight a star lasts
constexpr float kSearchAfter = 4.0f;      // seconds unseen before the police are said to be searching
constexpr float kArrestR = 2.8f;          // metres: an officer this near ...
constexpr float kArrestS = 3.0f;          // ... for so many seconds ...
constexpr float kArrestStill = 1.0f;      // ... while the player moves slower than this (m/s) and is on foot
constexpr int   kFinePerStar = 150;       // dollars a star, paid at an arrest
constexpr int   kOfficerFireStars = 2;    // an officer shoots from this level (below it he comes to arrest)
constexpr int   kSoldierFireStars = 1;    // a soldier shoots from this level

enum class Crime : uint8_t {
    ShotsFired = 0,     // a shot fired with people near enough to hear it
    Hurt = 1,           // somebody struck and left alive
    Kill = 2,           // somebody shot or killed
    KillArmed = 3,      // a police officer or a soldier killed
    ShotAtArmed = 4,    // a shot at or near the police or a soldier (its line passing them or a police car), or fired where one sees it
    kCount
};
inline const char* crime_name(Crime c) {
    switch (c) { case Crime::ShotsFired: return "shots fired"; case Crime::Hurt: return "somebody hurt"; case Crime::Kill: return "a kill";
                 case Crime::KillArmed: return "an officer or soldier killed";
                 case Crime::ShotAtArmed: return "shots at the police or soldiers"; default: return "?"; }
}
inline int floor_of(Crime c) {
    switch (c) { case Crime::ShotsFired: return 1; case Crime::Hurt: return 2; case Crime::Kill: return 3; case Crime::KillArmed: return 4; case Crime::ShotAtArmed: return 2; default: return 0; }
}
inline int units_for(int stars) { return std::clamp(stars, 0, kMaxStars); }

struct State {
    int   stars = 0;
    float unseen = 0.0f;       // seconds since the police (or a soldier) last saw the player
    float decay = 0.0f;        // seconds unseen toward the next star lost
    // A crime. Returns true when the level went up.
    bool crime(Crime c) {
        const int was = stars;
        const bool kill = c == Crime::Kill || c == Crime::KillArmed;
        stars = std::max(stars, floor_of(c));
        if (kill && was >= 3) stars = std::max(stars, was + 1);
        stars = std::min(stars, kMaxStars);
        unseen = 0.0f; decay = 0.0f;      // (a crime is seen by somebody: the search starts from here)
        return stars > was;
    }
    // Every frame: seen by the police or a soldier now?
    void tick(float dt, bool seen) {
        if (stars <= 0) { unseen = decay = 0.0f; return; }
        if (seen) { unseen = decay = 0.0f; return; }
        unseen += dt; decay += dt;
        while (decay >= kDecayS && stars > 0) { decay -= kDecayS; --stars; }
        if (stars == 0) unseen = decay = 0.0f;
    }
    // A shot of the player's. heard: somebody near enough to hear it; at_armed: it went at or near the police or a soldier, or
    // one of them saw it fired (ShotAtArmed: two stars at once - the officers fire back). Only heard: one star, and with a
    // level already no more (the search starts again). Returns true when the level went up.
    bool shot(bool heard, bool at_armed) {
        if (at_armed) return crime(Crime::ShotAtArmed);
        if (!heard) return false;
        if (stars >= 1) { unseen = 0.0f; decay = 0.0f; return false; }
        return crime(Crime::ShotsFired);
    }
    bool searching() const { return stars > 0 && unseen >= kSearchAfter; }
    void clear() { *this = State(); }
};

// AN ARREST: how long an officer has stood by a player who keeps still. tick() true: arrested now (once; it starts again).
struct Arrest {
    float t = 0.0f;
    bool tick(float dt, int stars, float officer_dist, float player_speed, bool on_foot) {
        if (stars <= 0 || !on_foot || officer_dist > kArrestR || player_speed > kArrestStill) { t = 0.0f; return false; }
        t += dt;
        if (t < kArrestS) return false;
        t = 0.0f;
        return true;
    }
};

}  // namespace vibe::game::wanted
