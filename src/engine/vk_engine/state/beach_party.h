#pragma once
// THE BEACH BAR'S EVENING, as it is this frame (places/beach_music.cpp keeps it; engine/beach_party.h has the
// rules): which track leads, its beat, how hard the evening goes. Read by the rig's lights and effects
// (places/beach.cpp) and by the dancers (npc_world.cpp).
#include "engine/beach_party.h"

namespace vibe {

struct BeachPartyNow {
    beachparty::Slot slot = beachparty::Off;       // the track whose beat leads (Off: no music)
    beachparty::Beat beat;                         // ... its beat by the clock everybody shares
    float energy = 0.0f;                           // 0 .. 1: the programme's, lower through a change of track
    float level = 0.0f;                            // the loudness at the speakers
    float hours = 0.0f, fair = 1.0f;               // the clock and the weather the beach's people keep
    bool  there = false;                           // the beach is in this world
    const char* title = "";
    double clock_s = 0.0;                          // the shared clock (s)
};
const BeachPartyNow& beach_party_now();

}  // namespace vibe
