#pragma once
// HOW EACH KIND OF CAR HANDLES when it is driven by its cage (engine/cage_car.h; docs/ARCHITECTURE.md
// "Cars driven by the cage"). One row a kind - the jeep first, then npc/car_kinds.h's order by folder.
// The rest of a car's numbers (engine, gears, brakes, grip, mass) stay in jeep.cpp init_jeep.
//
//   chassis_k      a cage beam's stiffness, N/m: low = the body twists visibly (a ladder-frame
//                  off-roader), high = a stiff shell (a sports car). The integrator takes any of it.
//   chassis_damp   1/s: how fast the chassis' own flex dies away
//   spring_hz      the springs' frequency under the car's weight; damping: share of critical
//   travel_up/down the wheel's travel above / below where it stands, as shares of its radius
//   long_travel    soft springs preloaded to stand near the end of their droop (the off-roaders)
//   antiroll       N/m between the two wheels of an axle (the rear 0.7 of it)
//   com_height, front_weight   where the mass is: the height of its centre, the share on the front axle
//   slide_drop     the share of grip a tyre loses sliding fast (comes back as the slide slows)
//   damping_speed  the springs' damping grows by this share up to 30 m/s (no float on the road)
//   flex_show      how much of the chassis' twist and bend the drawn body shows (1 = as simulated)
//   tyre_node_speed a tyre slips by its two cage points' own speed (chassis flex included) - the studied car's way
//   locked_diff    the driven wheels' spins pulled to their average (else limited-slip, as the rigid car's)
//   on             driven by its cage when VIBE_CAR_CAGE is not set (the kinds rolled out)
namespace vibe::npc {

struct CarHandling {
    const char* dir;
    bool  on;
    float chassis_k, chassis_damp;
    float spring_hz, damping, travel_up, travel_down;
    bool  long_travel;
    float antiroll, com_height, front_weight;
    float slide_drop, damping_speed, flex_show;
    bool  tyre_node_speed, locked_diff;
};

inline constexpr CarHandling kCarHandling[] = {
    //  dir          on     chassis_k chassis_damp hz    damp  up    down  long   antiroll com    front  drop   dspeed flex  nodes  locked
    { "jeep",        true,  3.0e6f,   18.0f,       1.25f, 0.40f,  0.55f, 0.20f, true,  1200.0f, 0.54f, 0.52f, 0.00f, 0.60f, 2.0f, true,  true  },
    { "sportscar",   true,  2.0e8f,   60.0f,       2.70f, 0.62f, 0.26f, 0.24f, false, 11000.0f, 0.40f, 0.42f, 0.14f, 0.00f, 1.0f, false, false },
    { "saloon",      true,  2.0e7f,   40.0f,       1.70f, 0.58f, 0.30f, 0.30f, false, 5500.0f, 0.52f, 0.54f, 0.12f, 0.20f, 1.0f, false, false },
    { "police",      true,  2.0e7f,   40.0f,       1.70f, 0.58f, 0.30f, 0.30f, false, 5500.0f, 0.52f, 0.54f, 0.12f, 0.20f, 1.0f, false, false },
    { "muscle",      true,  1.5e7f,   38.0f,       1.75f, 0.52f, 0.30f, 0.30f, false, 3800.0f, 0.50f, 0.56f, 0.20f, 0.15f, 1.0f, false, false },      // (2026-12-03: a soft live-axle coupe, nose-heavy; its tyres let go more than the others' once they slide)
    { "pickup",      true,  4.0e6f,   25.0f,       1.30f, 0.42f,  0.55f, 0.20f, true,  1600.0f, 0.70f, 0.57f, 0.00f, 0.60f, 2.0f, true,  true  },
    { "hatchback",   true,  2.0e7f,   40.0f,       2.00f, 0.60f, 0.30f, 0.30f, false, 6500.0f, 0.50f, 0.61f, 0.12f, 0.20f, 1.0f, false, false },
    { "estate",      true,  2.0e7f,   40.0f,       1.60f, 0.58f, 0.30f, 0.30f, false, 5000.0f, 0.53f, 0.55f, 0.12f, 0.20f, 1.0f, false, false },
    { "suv",         true,  6.0e6f,   28.0f,       1.35f, 0.45f,  0.55f, 0.20f, true,  2700.0f, 0.72f, 0.55f, 0.00f, 0.50f, 2.0f, true,  true  },
    { "van",         true,  1.0e7f,   35.0f,       1.60f, 0.55f, 0.32f, 0.30f, false, 4500.0f, 0.85f, 0.50f, 0.10f, 0.30f, 1.5f, false, false },
    { "ambulance",   true,  1.0e7f,   35.0f,       1.60f, 0.55f, 0.32f, 0.30f, false, 4500.0f, 0.88f, 0.50f, 0.10f, 0.30f, 1.5f, false, false },      // (the van with the kit: tools/ambulance)
    { "roadster",    true,  3.0e7f,   50.0f,       2.40f, 0.55f, 0.28f, 0.28f, false, 4000.0f, 0.45f, 0.50f, 0.15f, 0.10f, 1.0f, false, false },
    { "truck",       true,  4.0e6f,   25.0f,       1.15f, 0.42f,  0.55f, 0.20f, true,  5000.0f, 1.05f, 0.55f, 0.00f, 0.60f, 2.0f, true,  true  },
    { "tipper",      true,  4.0e6f,   25.0f,       1.10f, 0.42f,  0.55f, 0.20f, true,  6500.0f, 1.15f, 0.50f, 0.00f, 0.60f, 2.0f, true,  true  },      // (2026-12-01: the quarry's lorry when a player drives it - the truck's ladder frame, heavier and higher)
    { "bus",         true,  2.0e7f,   40.0f,       1.20f, 0.50f, 0.35f, 0.30f, false, 9000.0f, 1.00f, 0.50f, 0.08f, 0.40f, 1.0f, false, false },      // (2026-12-01: the shuttle bus when a player drives it - a stiff low-floor shell, 12.5 t)
    { "banger",      true,  4.0e7f,   45.0f,       1.40f, 0.46f, 0.50f, 0.32f, false, 3000.0f, 0.55f, 0.53f, 0.10f, 0.25f, 1.0f, false, false },      // (2026-12-04: the banger - a caged shell, raised on soft long-travel springs for dirt, a limited-slip rear axle (welded: a 31 deg lift-off slide on the tyre bench): engine/banger.h)
};

inline const CarHandling* car_handling(const char* leaf) {
    for (const CarHandling& h : kCarHandling) {
        const char* a = h.dir; const char* b = leaf;
        while (*a && *a == *b) { ++a; ++b; }
        if (!*a && !*b) return &h;
    }
    return nullptr;
}

// GETTING IN AND OUT, by kind (engine/car_entry.h; vk_engine/car_entry.cpp). The car's own measures - the door's
// hinge, its edges, sill and top, the seat's hip point, the roof - come from its model and car.json at load
// (jeep.cpp jeep_load; logged as "[entry]"); these are what the model cannot say:
//   variant    0 open-sided (a leg over the side), 1 low (drop down into the seat, a hand on the roof's
//              edge), 2 normal, 3 high (step up, the grab handle), 4 climb (the truck's step and handle)
//   door_deg   how far the door opens
//   handle_up  the outside handle's height, share of the door from its bottom
//   t_in       seconds of stepping in (the clip, warped to this seat); getting out takes 0.9 of it
//   lean_deg, lean_out  a passenger leaning out of the window to shoot: how far the body rolls out (degrees)
//              and the hips slide toward the door (m) - an open side or a low car needs less
struct CarEntryKind {
    const char* dir;
    int   variant;
    float door_deg, handle_up, t_in;
    float lean_deg, lean_out;
};
inline constexpr CarEntryKind kCarEntry[] = {
    //  dir          variant door  handle  t_in   lean   out
    { "jeep",        0,      0.0f, 0.00f,  1.10f, 18.0f, 0.12f },
    { "sportscar",   1,     62.0f, 0.62f,  1.55f, 30.0f, 0.20f },
    { "saloon",      2,     64.0f, 0.58f,  1.30f, 40.0f, 0.25f },
    { "police",      2,     64.0f, 0.58f,  1.30f, 40.0f, 0.25f },
    { "muscle",      2,     66.0f, 0.60f,  1.40f, 36.0f, 0.22f },
    { "pickup",      3,     66.0f, 0.55f,  1.45f, 36.0f, 0.25f },
    { "hatchback",   2,     64.0f, 0.58f,  1.25f, 40.0f, 0.25f },
    { "estate",      2,     64.0f, 0.58f,  1.30f, 40.0f, 0.25f },
    { "suv",         3,     66.0f, 0.55f,  1.45f, 36.0f, 0.25f },
    { "van",         3,     70.0f, 0.55f,  1.45f, 34.0f, 0.25f },
    { "ambulance",   3,     70.0f, 0.55f,  1.45f, 34.0f, 0.25f },
    { "roadster",    1,     60.0f, 0.65f,  1.45f, 24.0f, 0.15f },
    { "truck",       4,     72.0f, 0.50f,  1.80f, 34.0f, 0.28f },
    { "tipper",      4,     72.0f, 0.50f,  1.90f, 34.0f, 0.28f },      // (the climb up into the lorry's cab)
    { "bus",         3,      0.0f, 0.55f,  1.60f, 30.0f, 0.20f },      // (no door of its own beside the driver: up the step into the seat)
    { "banger",      2,     64.0f, 0.58f,  1.40f, 36.0f, 0.22f },      // (a two-door saloon; no glass in its doors)
};
inline const CarEntryKind* car_entry_kind(const char* leaf) {
    for (const CarEntryKind& h : kCarEntry) {
        const char* a = h.dir; const char* b = leaf;
        while (*a && *a == *b) { ++a; ++b; }
        if (!*a && !*b) return &h;
    }
    return nullptr;
}

}  // namespace vibe::npc
