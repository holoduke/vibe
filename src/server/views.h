// WHAT EACH CLASS OF ENTITY PUTS ON THE WIRE (replication.h Ent), and how a client turns what it was told
// back into what the game draws: the NPC world's views, the lights, the booms, the flares, the sharks.
// The packing and the unpacking of a class stand side by side here so that they cannot drift apart
// (tests/test_server.cpp, [net]).
#pragma once

#include "npc/npc.h"
#include "server/replication.h"
#include "server/world.h"

#include <vector>

namespace vibe::server {

// ---- somebody or a car of the NPC world -----------------------------------------------------------
// Not in the world at all (a car that is not out, somebody who is not there and in no car): no entity.
inline bool view_absent(const npc::View& v) { return v.hidden && (v.kind == npc::Kind::Car || v.car == npc::kNoCar); }
// The slow part, 16 bytes: kind | pose | seat | hidden; look; the car (2); act | style; item; mood; aim (3 x 3, cm).
// The tick: the act's time so far in twentieths of a second. Somebody who sits in a car has no place of
// his own on the wire (the car's is his).
void pack_view(const npc::View& v, Ent& e);
// False: not a view a sound server sends.
bool unpack_view(const Shown& s, npc::View& v);
// Every view of the list as an entity. `cut` (per view number, kept by the caller between calls) and
// `stamp_ms`: a change that is no movement - an act begun or ended, sat down or got up, into or out of a
// car - is noted with the time of this state, so that no client blends across it.
struct ViewCut { uint8_t act = 0, sit = 0, hidden = 0, kind = 0; bool have = false; uint32_t at = 0; };
void views_to_ents(const std::vector<npc::View>& views, uint32_t stamp_ms, std::vector<ViewCut>& cut, std::vector<Ent>& out);
// A client's views from what it was told (those not told: not in the world, as npc::World::apply leaves them).
// Always npc::kMaxViews of them.
void views_from_shown(const std::vector<Shown>& shown, std::vector<npc::View>& out);

// ---- the lights, the booms, the flares, the sharks ------------------------------------------------
void world_to_ents(const World& w, std::vector<Ent>& out);
// The client's side: `rep` as it is shown at the server's time `now_ms` (Replica::advance has been called),
// `dt` the frame's seconds (the booms move and the sharks' tails beat between what is told).
void show(World& w, const Replica& rep, double now_ms, float dt);

}  // namespace vibe::server
