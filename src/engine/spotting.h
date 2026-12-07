#pragma once
// THE PLANE SPOTTERS' VIEWPOINT (2026-12-07; the owner: "the other dirt road near the airfield has a dead end. that's
// good. at the dead end make a plane-spotting location: a little take-away caravan where you can buy something, a
// parking spot, some people spotting etc."). Its model, sidecar, ground and people are a PLACE PACKAGE
// (assets/places/spotting, tools/spotting/make_spotting.py); what is behaviour is vk_engine/places/spotting.cpp. These
// are the numbers both need - KEEP IN STEP with the script. Offsets are game space (x east, z south) from the place's
// `at` (places::home().origin(kId, ...)). No engine types: tests/test_spotting.cpp.
#include <glm/glm.hpp>

#include <cmath>
#include <cstddef>

namespace vibe::spotting {

constexpr const char* kId = "spotting";
constexpr glm::vec3 kAt{1069.0f, 98.0f, -181.0f};          // (the package's `at`: the fallback when it is not loaded)
// Where somebody stands at the caravan's counter to buy (the middle of the three places before the hatch), and how near
// a player has to be to it.
constexpr glm::vec2 kCounter{-10.30f, -0.90f};
constexpr float kReach = 2.6f;
// The parking's bays (their middle; the cars stand nose east, toward the timber stops).
constexpr glm::vec2 kBays[4] = { { 13.5f, 12.6f }, { 13.5f, 9.6f }, { 13.5f, 6.6f }, { 13.5f, 3.6f } };
constexpr float kBayYaw = 1.5707963f;                       // (the game's yaw of "east": forward = (sin, -cos))
// What the caravan sells (the chalkboard's menu, in its order) and what each costs.
struct Item { const char* name; const char* what; int price; };
constexpr Item kMenu[] = {
    { "COFFEE", "a coffee", 3 }, { "TEA", "a tea", 2 }, { "HOT CHOCOLATE", "a hot chocolate", 3 }, { "HOT DOG", "a hot dog", 5 },
    { "BACON ROLL", "a bacon roll", 5 }, { "SOUP OF THE DAY", "a soup of the day", 4 }, { "CAKE", "a slice of cake", 3 }, { "COLD DRINK", "a cold drink", 2 },
};
constexpr int kMenuN = int(sizeof(kMenu) / sizeof(kMenu[0]));

// Is a player standing at `p` (game x, z) close enough to the counter of the place at `at`?
inline bool at_counter(glm::vec2 p, glm::vec3 at) {
    const glm::vec2 c(at.x + kCounter.x, at.z + kCounter.y);
    const glm::vec2 d = p - c;
    return d.x * d.x + d.y * d.y <= kReach * kReach;
}
// A purchase: item k (wrapped) for the cash there is. True and the cash less the price when it is enough; else
// false and the cash as it was.
inline bool buy(int k, long long& cash) {
    const Item& it = kMenu[((k % kMenuN) + kMenuN) % kMenuN];
    if (cash < it.price) return false;
    cash -= it.price;
    return true;
}

}  // namespace vibe::spotting
