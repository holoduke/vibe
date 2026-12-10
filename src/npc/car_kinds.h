#pragma once
// THE KINDS OF CAR (2026-11-27): one list for the NPC engine (which kind a driver drives, how
// fast, how long it is) and for the renderer (which model it is shown with, jeep.cpp). A car's
// `look` byte carries both its kind and its paint: kind = look % kCarKinds, paint = (look /
// kCarKinds) % 10. The order is the wire's (an agent's look, NpcCarTaken::kind): adding a kind
// at the end changes the meaning of every look, so it is a protocol change (net_state.h).
#include <cstdint>

namespace vibe::npc {

enum CarKind : uint8_t {
    kSportsCar = 0, kSaloon = 1, kPickup = 2, kHatchback = 3, kEstate = 4, kSuv = 5, kVan = 6, kRoadster = 7, kTruck = 8,
    kAmbulance = 9,            // (2026-12-01: npc/medic.h's; no share of the traffic - net_state.h protocol 19)
    kTipper = 10,              // (2026-12-01: the quarry's lorries, npc/quarry.h; no share of the traffic - protocol 21)
    kBus = 11,                 // (2026-12-01: the shuttle bus as a players' car - taken from the NPC world, which draws its own; no share - protocol 24)
    kCarKinds = 12
};

struct CarKindInfo {
    const char* dir;       // assets/<dir>: the model (jeep.cpp init_jeep)
    uint8_t     share;     // how many in a hundred of the traffic drive one (make_driver)
    float       v_max;     // the most its driver wants, as a share of the common pace (1 = no limit below the class's)
    float       accel;     // the most it speeds up by, m/s2 (the class's own if lower)
    float       half_l;    // half its length and width on the ground (the traffic's gaps, a walker's way round it);
                           // never under the 2.35 x 1.02 every car had before: the traffic's margins were tuned on it
    float       half_w;    // (the traffic keeps every car at 1.02: its passing rules were tuned on it, and a wider
                           //  outline for the truck (1.22) let a car pull in beside it - the half-hour test, 2026-11-27)
    bool        station;   // it may turn into the service station (fits a pump lane and a bay)
};

// (shares add up to 100; the van and the truck are slow, the truck too long for the station)
inline constexpr CarKindInfo kCarKind[kCarKinds] = {
    { "sportscar", 7,  9.0f,  9.0f, 2.35f, 1.02f, true  },
    { "saloon",    16, 9.0f,  9.0f, 2.45f, 1.02f, true  },
    { "pickup",    10, 1.05f, 9.0f, 2.70f, 1.02f, true  },
    { "hatchback", 18, 9.0f,  9.0f, 2.35f, 1.02f, true  },
    { "estate",    14, 9.0f,  9.0f, 2.45f, 1.02f, true  },
    { "suv",       15, 9.0f,  9.0f, 2.40f, 1.02f, true  },
    { "van",       10, 0.88f, 1.5f,  2.70f, 1.02f, true  },
    { "roadster",  4,  9.0f,  9.0f, 2.35f, 1.02f, true  },
    { "truck",     6,  0.76f, 1.1f,  3.15f, 1.02f, false },
    { "ambulance", 0,  1.0f,  9.0f,  2.70f, 1.02f, false },      // (the hospital's: never drawn for the traffic)
    { "tipper",    0,  0.70f, 1.0f,  3.20f, 1.02f, false },      // (the quarry's: never drawn for the traffic)
    { "bus",       0,  0.70f, 1.1f,  4.45f, 1.02f, false },      // (the shuttle: npc.cpp "THE BUS" drives it; this row only names its model, assets/bus)
};

// THE MUSCLE CAR (2026-12-03; assets/muscle, tools/muscle/make_muscle.py): a kind for the EYE only. To the NPC
// engine and on the wire it is a saloon - a thirteenth kind would not fit a look (21 paints x 12 kinds is 252 of
// 256) and would change what every look means. Every machine shows the saloons whose paint slot is 1, 5, 9, 13
// or 17 (a quarter of them: 4 in a hundred of the traffic) with the muscle car's model: car_show_kind. A taken
// one goes over the wire as a saloon with such a look (car_look_muscle).
constexpr int kMuscle = kCarKinds;
inline constexpr const char* kMuscleDir = "muscle";
// THE JEEP AND THE RECOVERY TRUCK (2026-12-05), two more kinds for the eye only, as the muscle car. The owner: "there
// is only one jeep. make it more common" - a third of the SUVs (paint slots 2, 5, 8, ... 20: 5 in a hundred of the
// traffic, the parked cars and the commuters) are shown with the jeep's model (assets/jeep). "dispatch a service
// that collect broken cars" - the depot's recovery trucks (npc/works.h) are trucks whose paint slot is kTowSlot,
// shown with assets/towtruck; car_look never gives a truck of the traffic that slot (no flatbed without its bed).
constexpr int kJeep = kCarKinds + 1, kTow = kCarKinds + 2;
inline constexpr const char* kJeepDir = "jeep";
inline constexpr const char* kTowDir = "towtruck";
constexpr int kTowSlot = 20;
// THE ROAD ROLLER (2026-12-05, the owner: "drive all cars"; assets/roller, tools/works/make_roller_car.pl): no kind of
// the traffic and no look - the works' teams draw their rollers themselves (works_world.cpp). A taken one goes over the
// wire as this kind (NpcCarTaken::kind, net_state.h protocol 40), the only shown kind that is its own wire kind.
constexpr int kRoller = kCarKinds + 3;
inline constexpr const char* kRollerDir = "roller";
// THE POLICE CAR (2026-12-10, the owner: police cars "must look like police"; assets/police, tools/police/make_police.py):
// the saloon in a patrol car's livery. For the eye only, and not by the look: every car the NPC world says is the police's
// (View::style kCarPolice) is drawn with it, whatever its look's kind (jeep.cpp npc_cars_place). Never a players' car.
constexpr int kPoliceCar = kCarKinds + 4;
inline constexpr const char* kPoliceDir = "police";
inline int car_kind(uint8_t look) { return int(look % kCarKinds); }
inline int car_show_kind(uint8_t look) {
    const int k = int(look % kCarKinds), s = int(look / kCarKinds) % 21;
    if (k == kSaloon && s % 4 == 1) return kMuscle;
    if (k == kSuv && s % 3 == 2) return kJeep;
    if (k == kTruck && s == kTowSlot) return kTow;
    return k;
}
// The look of a recovery truck (one livery for all of them), and an SUV's look moved to the nearest jeep slot.
constexpr uint8_t kTowLook = uint8_t(kTowSlot * kCarKinds + kTruck);
inline uint8_t car_look_jeep(uint8_t look) { const int s = int(look / kCarKinds) % 21; return uint8_t((s - s % 3 + 2) % 21 * kCarKinds + kSuv); }
// What a shown kind is on the wire and to the NPC engine.
inline int car_wire_kind(int show) { return show == kMuscle ? int(kSaloon) : show == kJeep ? int(kSuv) : show == kTow ? int(kTruck) : show; }
inline uint8_t car_look_muscle(uint8_t look) { return car_show_kind(look) == kMuscle ? look : uint8_t(((int(look / kCarKinds) % 5) * 4 + 1) * kCarKinds + kSaloon); }
inline int car_paint(uint8_t look) { return int(look / kCarKinds) % 10; }
// A look of that kind keeping (as far as it can) the paint of `look`.
inline uint8_t car_look(int kind, uint8_t look) {      // (21 x 12 kinds: under 256)
    int s = int(look) / kCarKinds % 21;
    if (kind == kTruck && s == kTowSlot) s = kTowSlot - 1;      // (the recovery trucks' livery is theirs: kTowLook)
    return uint8_t(s * kCarKinds + kind);
}
// THE PAINT'S FINISH (2026-12-01, the owner: "cars should be a bit reflective, like in real life ... also some
// matte versions for sport versions"). The look's paint slot is look / kCarKinds, 0..20 (car_look keeps 21 of
// them); car_paint above is its colour, slot % 10. The finish comes from the slot and the kind - no more bits on
// the wire, every machine works out the same: matte for a third of the sports cars and roadsters and a seventh of
// the rest (its colour then from a matte list of its own: car_matte_colour), else a clear coat over solid or
// metallic-flake paint by the colour (silver, red, blue, graphite, bronze, blue-grey are metallic). The
// ambulance, the tipper and the bus keep their own paint (gloss; the tipper's coat dulled by its work).
enum PaintFinish : uint8_t { kFinishGloss = 0, kFinishMetallic = 1, kFinishMatte = 2, kFinishWork = 3 };
inline int car_paint_slot(uint8_t look) { return int(look / kCarKinds) % 21; }
inline PaintFinish car_finish(uint8_t look) {
    const int k = car_kind(look), s = car_paint_slot(look);
    if (k == kTipper) return kFinishWork;
    if (k == kAmbulance || k == kBus) return kFinishGloss;
    const int r = (s * 13 + 5) % 21;                                   // (a shuffle of the 21 slots)
    if (r < ((k == kSportsCar || k == kRoadster) ? 7 : 3)) return kFinishMatte;
    switch (s % 10) { case 0: case 3: case 4: case 5: case 7: case 8: return kFinishMetallic; default: return kFinishGloss; }
}
// Which of the matte colours (0 black, 1 grey, 2 army green, 3 deep blue) a matte look wears.
// (by the slot's place in the shuffle: the 3 matte slots of the other kinds are black, grey, army green;
//  the 7 of the sports cars all four)
inline int car_matte_colour(uint8_t look) { return ((car_paint_slot(look) * 13 + 5) % 21) % 4; }
// A kind for a random number 0..1, by the shares above.
inline int car_kind_pick(float u) {
    int acc = 0;
    for (int k = 0; k < kCarKinds; ++k) { acc += kCarKind[k].share; if (u * 100.0f < float(acc)) return k; }
    return kSaloon;
}

}  // namespace vibe::npc
