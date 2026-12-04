#pragma once
// WHICH GROUND AN NPC CAR IS DRAWN ON (2026-12-04, the owner: "cars stuck inside the exit ramp at the big
// interchange"). A car of the NPC world knows its lane's height (right to about a metre: the lane's middle, no
// cross fall, no relief). What is drawn under its wheels is the ground as drawn - but at a flyover or a ramp's
// sheet there are two: the land, and the deck over it. The rule was "the land, unless it is more than 2.5 m from
// the car's own height; then the deck" - which, wherever a deck is LESS than 2.5 m over the land (the last 30 - 40 m
// of every flyover, and all of a sheet lying 0.3 m over its shelf), drew the car on the land: inside the ramp.
// The rule now: of the land and the deck of the line the car is on, the one NEARER its own height; neither within
// `reach`: its own height.
#include <cmath>

namespace vibe::npc {

inline float car_level(float own, float land, bool has_deck, float deck, float reach = 2.5f) {
    const bool deck_ok = has_deck && std::abs(deck - own) <= reach;
    const bool land_ok = std::abs(land - own) <= reach;
    if (deck_ok && (!land_ok || std::abs(deck - own) < std::abs(land - own))) return deck;
    if (land_ok) return land;
    return own;
}

} // namespace vibe::npc
