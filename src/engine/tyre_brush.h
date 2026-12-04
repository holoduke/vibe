#pragma once
// THE BRUSH TYRE (2026-12-04; docs/ARCHITECTURE.md "The brush tyre"): after the study of the reference
// racing game, made our own way. No Vulkan, no Jolt, no allocation: plain numbers in, plain numbers out.
//
// The contact patch is a row of bristles (`elements`, 8). Its length comes from how far the tyre is
// pressed flat by its load (a vertical spring), so a loaded tyre has a longer patch and with it more
// cornering stiffness - no table. A bristle enters at the patch's front undeflected and is bent as it
// travels back: along by the slip ratio, across by the slip angle, both growing with the distance from
// the front. The load is spread over the patch as a flat-topped hump. Each bristle is tested alone:
// its stress against what its share of the load holds (one ellipse for along and across together).
// One that holds gives its elastic force; one that does not SLIDES, and gives the sliding friction
// against the way the patch really slides over the ground - less than the holding friction, and less
// again the faster it slides. Summed: the force along, the force across, the aligning torque (the
// force's lever about the patch's middle) and the share of the patch that still holds. A curve with a
// peak and a fall after it, the loss of cornering under power or brakes, the wheel that pulls straight:
// all of it comes out of the one loop, nothing is a separate formula.
//
// The slips are not read off the speeds directly: they FOLLOW them over a rolled distance (the
// relaxation length - a tyre's side wall has to be wound up before it pushes). That is what makes a
// tyre behave at a crawl and at a standstill: with no rolling the "slip" is the patch's own
// displacement, a spring that holds a car on a slope. A damping term at low speed stills it.
//
// Signs: x along the wheel's heading, y across (to the right of it, any handed frame: the force across
// opposes the patch's speed across). `fx` > 0 drives the car forward.
namespace vibe::tyre {

// What the tyre stands on, as changes to the tyre - not one friction number (loose ground is mainly a
// softer bite and less grip once sliding, with a peak not much lower).
struct Surface {
    float stiffness = 1.0f;       // share of the bristles' stiffness (how sharply the force builds)
    float grip_hold = 1.0f;       // share of the holding friction
    float grip_slide = 1.0f;      // share of the sliding friction
    float load_power = 0.0f;      // added to the tyre's load sensitivity (soft ground: a heavy wheel digs in)
    float rolling = 0.0f;         // rolling resistance, share of the load
};
// Vibe's ground kinds (jeep.cpp "THE GROUND UNDER EACH WHEEL": road, grass, sand, snow, rock).
enum Ground : int { kRoad = 0, kGrass, kSand, kSnow, kRock, kGroundCount };
const Surface& surface_of(int ground);
const char*    ground_name(int ground);
// The surface for the two numbers the car is given per wheel (PhysicsWorld::vehicle_set_surface: a share
// of grip, a drag) - they are followed over a moment and scaled by a flat tyre or a bent wheel, so the
// surface is found between the kinds' rows by the grip, and what the grip has less than the lowest row
// (a flat tyre) scales it all. `drag` is taken as the rolling resistance as it is.
Surface surface_from(float grip, float drag);

struct Params {
    float radius = 0.34f;
    float load_ref = 4000.0f;     // N: the load the numbers below are given at (the wheel's share of the car's weight)
    float sag = 0.045f;           // how far the tyre is pressed flat at load_ref, share of the radius (sets the patch's length)
    float stiff_lat = 40.0f;      // cornering stiffness at load_ref: force across per unit of tan(slip angle), share of the load
    float stiff_lon = 34.0f;      // the same along, per unit of slip ratio
    float relax_lat = 0.10f;      // m rolled until the slip angle has followed
    float relax_lon = 0.10f;      // m, the slip ratio
    float mu = 1.0f;              // holding friction at load_ref on the road
    float slide_ratio = 0.94f;    // sliding friction / holding friction, sliding slowly
    float slide_fade = 0.10f;     // the share of the sliding friction lost sliding fast ...
    float slide_speed = 5.0f;     // ... half of it at this sliding speed (m/s)
    float load_power = 0.08f;     // friction ~ (load / load_ref)^-load_power
    float shape = 4.0f;           // the load's spread along the patch: 1 - |s|^shape (2: a parabola; higher: flatter)
    float press_shift = 0.35f;    // the load moves along the patch with the slip ratio (driven: to the back)
    float low_speed = 3.0f;       // m/s of rolling under which the standstill damping acts
    float damp = 0.22f;           // s/m: the standstill damping (slip per m/s of patch speed)
    int   elements = 8;
};

struct State { float kappa = 0.0f, tan_a = 0.0f; };       // the slips as followed (kappa: ratio along, tan_a: across)

struct In {
    float load = 0.0f;            // N on the wheel
    float v_lon = 0.0f;           // the patch's speed over the ground along the wheel's heading (m/s)
    float v_lat = 0.0f;           // ... and across
    float v_roll = 0.0f;          // the wheel's rolling speed (spin x radius, m/s)
    float dt = 0.0f;
    // The inverse of the mass the patch moves along / across (1/kg; 0: unknown). The standstill damping
    // is held under what would stop the patch within about two steps, whatever the step.
    float inv_mass_lon = 0.0f, inv_mass_lat = 0.0f;
};

struct Out {
    float fx = 0.0f, fy = 0.0f;   // N, in the wheel's frame (fy opposes v_lat)
    float mz = 0.0f;              // N m about the ground's normal: positive turns the wheel's heading toward +y
    float hold = 1.0f;            // share of the patch (by bristles) that still holds, 0..1
    float slide_speed = 0.0f;     // m/s the patch slides at
    float patch = 0.0f;           // m, the patch's length
    float f_roll = 0.0f;          // N, rolling resistance (opposes v_lon; its sign is in it)
};

// The patch's length for a load (m).
float patch_length(const Params& p, float load);
// The force for given slips, no memory (the steady tyre: the curves). `v_sx`, `v_sy`: the patch's sliding
// velocity (v_lon - v_roll, v_lat), which gives the sliding bristles their direction and the sliding speed.
Out force(const Params& p, const Surface& s, float load, float kappa, float tan_a, float v_sx, float v_sy);
// One step: the slips follow the speeds, then the force. No allocation.
Out step(const Params& p, const Surface& s, State& st, const In& in);
// The most force across the steady tyre gives at load_ref on the road, as a share of mu x load (a little
// under 1: at the peak the last bristles already slide). A car that wants a given peak grip divides by it.
float peak_share(const Params& p);

// THE STABILITY HELPER (the same study; the rule for which way it may act is ours): a turning moment on
// the car from the difference between its two axles' speeds sideways. `v_rear`: the rear axle's speed
// across the car; `v_front`: the front axle's speed across the FRONT WHEELS (as steered). A car that goes
// where its wheels point has both at nothing, so the difference is how much faster the car turns than it
// is steered (x the wheelbase): a tail stepping out, a spin beginning, a car still turning after the wheel
// was let go. Inside the dead band nothing; past it a linear and a square term, capped; stronger off the
// throttle; by the wheels on the ground; nothing at a crawl. It only ever takes turning AWAY: a car that
// turns less than steered (the nose running wide) is left to its tyres - helped round, it was turned
// until the tail let go too (measured: lifting off in a bend at 90 km/h, 20 degrees of slide against 5).
// `yaw_rate`: about +y. Returns the angular acceleration for the car about its up axis (rad/s2), a
// right-handed turn about +y, for a car whose front is toward -z and whose "across" is +x.
struct Stability {
    float strength = 1.0f;        // 0: none (per kind of car: kind_stability)
    float band = 0.4f;            // m/s of difference that is left alone
    float linear = 4.0f;          // rad/s2 per m/s past the band ...
    float square = 2.0f;          // ... and per (m/s)^2
    float cap = 7.0f;             // rad/s2 at most
    float off_throttle = 1.5f;    // times this with the pedal up
    float fade_lo = 4.0f, fade_hi = 10.0f;      // m/s: nothing under fade_lo, all of it over fade_hi (a doughnut, parking: left alone)
};
float stability_yaw(const Stability& s, float v_rear, float v_front, float yaw_rate, float speed, float throttle, int wheels_down);
// How much of the helper a kind of car gets (the folder's name: "muscle", "jeep" ...; unknown: 1).
float kind_stability(const char* leaf);

// THE SWITCH between the tyre models for the cars a player drives (cage_car.cpp): the tyre before this one
// (one grip spent along and across as impulses) is what the cars drive on; the brush tyre is switched on
// with VIBE_TYRE_BRUSH=1 or the settings key `car_tyre_brush` (jeep.cpp passes it on; read live, so the two
// can be compared while driving). VIBE_TYRE_OLD=1: the tyre before it, whatever the settings say.
// VIBE_CAR_STAB=0: the brush tyre without the stability helper.
bool use_brush();
void set_brush_from_settings(bool brush);
bool stability_on();

}  // namespace vibe::tyre
