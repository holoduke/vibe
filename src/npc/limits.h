#pragma once
// How many there can be in the NPC world - the numbers other modules size their tables by (the network's
// packets, the renderer's per-number state). A header of its own (2026-12-03) so that those modules need not
// read npc/npc.h, which changes daily (docs/ARCHITECTURE.md "Build speed").
#include <cstdint>

namespace vibe::npc {

constexpr int   kMaxAgents = 429;             // (422 until the shopping centre's bus stop's seven riders, 2026-12-10 - net_state.h protocol 52; 366 until the shopping centre's 56 people - 20 clerks, 28 shoppers, 8 talking in its groups -, 2026-12-10 - net_state.h protocol 49; 336 until the spotters' viewpoint's vendor and spotters, 2026-12-07 - net_state.h protocol 46; 330 until the beach guests' six more cars, 2026-12-07 - net_state.h protocol 45; 300 until the power station's 30 guards and staff, 2026-12-06 - net_state.h protocol 44; 276 until the beach bar's evening crowd the same day: 22 more guests and a DJ - protocol 43; 230 until 2026-12-06: the beach's 36 people, then 270 until its guests' 6 cars the same day - net_state.h protocol 42; 100 until 2026-11-26: the pavilion and the launch pad got people of their own; 160 until 2026-11-27: the airfield's)
// THE COMMUTERS (2026-12-01, npc/commute.h): up to kMaxCommuters cars with their drivers, between the
// airfield / the service station and the tower. Their views come after the agents': a commuter k has the
// car view kMaxAgents + 2k and the person view kMaxAgents + 2k + 1 (fixed numbers, so a renderer's
// per-number state stays with the same car). kMaxViews: every number there can be (View::id < kMaxViews).
constexpr int   kMaxCommuters = 300;
constexpr int   kMaxViews = kMaxAgents + 2 * kMaxCommuters;

} // namespace vibe::npc
