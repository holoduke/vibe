#pragma once
// THE CAGE-DRIVEN CAR (2026-11-27; docs/ARCHITECTURE.md "Cars driven by the cage"): plan F of the
// study of the reference off-road game, made our own way. The car's mass lives in the points of its
// cage (car_damage.h build_cage: 32 points, 160 beams); the beams are stiff springs with damping;
// each wheel hangs on the two cage points beside it through a spring-damper with bump stop and
// travel limits; engine, brakes, steering and the tyres act at those points; what the body meets
// acts on the points nearest the contact. No Vulkan, no Jolt in here - the world is asked through
// World (PhysicsWorld implements it with Jolt's queries; the tests with a flat floor).
//
// The integrator (step): the time is cut into substeps of about 1/1440 s. In each, from the points
// the car's rigid frame is found (centre of mass, the best-fitting rotation, its velocity and spin);
// the suspension and tyre forces and the drive are applied as velocity changes at the wheels'
// points (the tyres as impulses limited by the friction circle: no stiff slip curve to blow up);
// gravity and the air; then a position step whose beams and contacts are solved as constraints
// with compliance (XPBD) - a stiff beam is a small compliance, not a large force, so a stiff
// chassis or stiff springs cannot make it unstable; then the velocities from the positions, and
// the chassis' damping (what moves against the rigid motion is taken out at a rate). The ground
// under each wheel and what the body touches are asked once per step and held as planes over its
// substeps.
#include "engine/physics_world.h"
#include "engine/tyre_brush.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace vibe::cage_car {

struct Params {
    PhysicsWorld::VehicleDesc d;                           // mass, wheels, springs, engine, grip ... (as for Jolt's vehicle)
    std::vector<glm::vec3> nodes;                          // the cage's points (the car's frame)
    std::vector<std::pair<uint8_t, uint8_t>> beams;
    float chassis_k = 3.0e7f;                              // a beam's stiffness, N/m
    float chassis_damp = 30.0f;                            // 1/s: how fast what moves against the rigid motion dies away
    float substep = 1.0f / 1440.0f;                        // s (the most a substep may be)
    float crush_g = 30.0f;                                 // the load, in the car's own weights, its structure gives way at (0: every beam at 1.2 % strain, as before 2026-12-04)
    float crush_paths = 8.0f;                              // the beams that carry that load side by side
    float crush_min = 0.0015f;                             // the least strain a beam yields at
    // THE CORE (2026-12-04, round 3): part of the mass is moved off the shell's corners into one hidden point
    // per station, inside the shell (engine, seats, people, fuel), so that the roll inertia is `core_roll` times
    // a solid box of the body's size; 0: all the mass on the shell, as before (also VIBE_CAR_CORE=0).
    float core_roll = 1.0f;
    // The rear axle's share of the front's anti-roll bar and of its brake torque (per wheel). The cars were tuned with
    // 0.7 and 0.6; a car modelled on a real one gives its own (the reference car of tests/test_car_compare.cpp: no
    // rear bar, a quarter of the front's brake).
    float antiroll_rear = 0.7f;
    float brake_rear = 0.6f;
    // ABS (2026-12-04): each wheel's brake eased while its slip ratio is past the tyre's best (`abs_slip`), as a
    // road car's anti-lock does - the brakes can be as strong as the grip asks without the wheels locking. 0: none
    // (the driver's aids off; VIBE_CAR_ABS=0 for every car). Not the handbrake.
    float abs = 1.0f;
    float abs_slip = 0.10f;
};

// Something the body touches (World::collide): `p` the point on the car, `q` the point on what it
// touches, `n` the way out of that toward the car, `friction`, `other` (a car's key + 1, else 0).
struct Contact { glm::vec3 p{0.0f}, q{0.0f}, n{0.0f, 1.0f, 0.0f}; float friction = 0.5f; uint32_t other = 0; bool ground = true; float depth = 0.0f; };      // (depth under 0: not touching yet - found ahead of the step)
// What the car tells of what it touched (for damage): `normal` out of the car.
struct Hit { glm::vec3 point{0.0f}, normal{0.0f}; float closing = 0.0f, slide = 0.0f; bool fresh = false; uint32_t other = 0; };

// The brush tyre a car's wheel is given (Car::init): its numbers at `load_ref` N (the weight the wheel carries), its
// holding friction set so that the most it gives is `mu` x the load. And the slip angle (rad) at which that tyre gives
// the most across - where a driver's steering does its best work (key_lock).
tyre::Params brush_tyre(const PhysicsWorld::VehicleDesc& d, bool rear, float load_ref, float mu);
float brush_peak_angle(const PhysicsWorld::VehicleDesc& d);

// THE KEY'S STEERING LOCK (2026-12-04; jeep.cpp jeep_tick, and the same call in tests/test_car_compare.cpp). A key is
// all or nothing, so the wheels are turned as far as the tyres can use at this speed, no further: the angle for the
// tightest circle the grip allows (wheelbase x the sideways acceleration asked / speed squared) PLUS the slip angle
// at which the tyre grips best (`peak_angle`; an impulse tyre has none - then a little, 2 - 5 degrees, as before).
// With the brush tyre that is about 15 degrees at 100 km/h - what a soft road tyre needs, and what the reference
// game's speed-limited steering gives there. COUNTER-STEER: steered toward the way the car slides (`slip`: the body's
// slip angle, rad, + when the car moves to the right of where its nose points; `steer_in` + to the right), the lock
// opens by that slip angle - catching a slide needs the wheels pointed where the car goes. `held_ramp` 0..1: how long
// the key has been held (a long hold: all of the grip). Returns the share of full lock (0.05 .. 1).
struct KeyLock {
    float speed = 0.0f, wheelbase = 2.7f, a_grip = 10.0f, held_ramp = 0.0f, peak_angle = 0.0f, slip = 0.0f, steer_in = 0.0f, max_steer = 0.6f;
};
inline float key_lock(const KeyLock& k) {
    const float ramp = std::clamp(k.held_ramp, 0.0f, 1.0f);
    const float base = 0.035f + (0.085f - 0.035f) * ramp;
    const float tyre = k.peak_angle * (0.6f + 0.4f * ramp);
    float lock = std::atan(k.wheelbase * k.a_grip / std::max(k.speed * k.speed, 1.0f)) + std::max(base, tyre);
    if (k.steer_in * k.slip > 0.0f) lock += std::min(std::abs(k.slip), 0.8f);
    return std::clamp(lock / std::max(k.max_steer, 0.1f), 0.05f, 1.0f);
}

// THE ROUND OUTLINE (2026-12-05): the cage's four corners per station make a box-like section. A box that
// rolls swaps the edge it turns about at each face, and every swap is an inelastic blow: landing on the flat
// roof took two thirds of a roll's rate, so a car tipped at 100 km/h stopped after half a turn to one turn.
// A car's section is round - the doors bulge out to the sill's width at the belt line, the roof is crowned -
// so the outline adds those points: per station the belt either side (the lower corner's width, 40 % of the
// way up to the roof) and three points of the roof's crown (up to the mesh's top, 4 cm over the roof
// corners) - over the cabin only (the stations whose roof is within 15 cm of the top; bonnet and boot keep their
// corners, so the crash tests meet what they met). Each is a fixed mix of its station's corners plus an offset in
// the car's frame: it follows dents.
// The game's body shape (physics_world.cpp, vehicle_create) carries the same points as a convex hull over the
// cabin; the tests' worlds collide Car::contact_points_world(). VIBE_OLD_OUTLINE=1: the corners only.
struct OutlinePoint { int station = 0; glm::vec4 w{0.0f}; glm::vec3 off{0.0f}; };
std::vector<OutlinePoint> outline(const std::vector<glm::vec3>& nodes);     // nodes: four per station (car_damage::build_cage)
// The outline as points in the nodes' frame: the corners, then outline(nodes)'s points.
std::vector<glm::vec3> outline_points(const std::vector<glm::vec3>& nodes);

// THE BODY'S OWN GRIP ON THE GROUND (2026-12-07; the owner: "when the car jumps and hits the ground, less sliding,
// more friction, so the nose sticks and the car flips; same sideways"). What the body touches of the ground (not a
// car, not a standing face) grips by the surface (road 0.9, rock 0.72, grass 0.64, sand 0.5, snow 0.34 - from the
// wheels' surface grip g as 0.9 g^1.5), not by the tyres' share of the ground's 0.5; a flat panel lying flat on it
// (roof, door, floor) slides on 0.7 of that; and a point that struck the ground hard DIGS IN: up to +1.0 of grip
// for a moment (0.4 s fading), so a bumper or sill that lands catches and levers the car over it. Friction is still
// Coulomb (what the contact's push allows) and only takes sliding speed away: no energy is put in.
// body_grip_mu() is that rule (tests). The settings key `car_body_grip` scales it: 1 the rule, 0 as before (the
// tyres' grip x the ground's friction, no digging in); jeep.cpp passes it on live.
void  set_body_grip(float s);
float body_grip();
// mu of a body point on the ground: surface grip `g` (the wheels'), `flat` 0..1 (how squarely a panel lies on it),
// `dig` the digging-in it has (0..1), `old_mu` what it was before the rule, `s` the setting.
float body_grip_mu(float g, float flat, float dig, float old_mu, float s);

class Car;
class World {
public:
    virtual ~World() = default;
    virtual void collide(const Car& car, std::vector<Contact>& out) = 0;
    // A ray: the distance along `dir` (unit) to the first ground within `len`, and the ground's normal.
    virtual bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& n) = 0;
};

class Car {
public:
    void init(const Params& p, const glm::mat4& pose);
    // forward -1..1 (under 0: backwards), right -1..1, brake 0..1, handbrake 0..1, pedal: what the driver asks (the gearbox's)
    void input(float forward, float right, float brake, float handbrake, float pedal);
    void set_burnout(bool on) { burnout_ = on; }
    void set_surface(const float grip[4], const float drag[4]);
    // A wheel torn off (car_damage: a very hard blow at it, 2026-11-28): no spring, no tyre, no drive there - that
    // corner comes down on to the body's own contact and drags.
    void wheel_off(int w, bool off = true) { if (w >= 0 && w < 4) { off_[w] = off; wake(); } }
    bool wheel_is_off(int w) const { return w >= 0 && w < 4 && off_[w]; }
    void step(float dt, World& w);

    // the rigid frame (the body's origin: on the ground under mid-wheelbase, as built)
    glm::mat4 pose() const;
    glm::vec3 velocity() const { return v_cm_; }
    glm::vec3 angular_velocity() const { return w_; }
    glm::vec3 com() const { return org_ + c_; }
    glm::mat3 rotation() const { return R_; }
    glm::mat3 inertia() const { return glm::inverse(Iinv_); }      // (about the centre of mass, world axes; tests)
    struct Wheel { glm::mat4 xf{1.0f}; bool contact = false; float spin = 0.0f, slip = 0.0f, len = 0.3f, roll = 0.0f, load = 0.0f; };
    const Wheel& wheel(int w) const { return wheel_[w]; }
    // the brush tyre (engine/tyre_brush.h): whether this car is on it now; the share of wheel w's patch that
    // still holds (1 on the tyre before it); the stability helper's turn at the last substep (rad/s2)
    bool  brush() const { return P_.d.tyre_model < 0 ? tyre::use_brush() : P_.d.tyre_model > 0; }
    float tyre_hold(int w) const { return w >= 0 && w < 4 ? hold_[w] : 1.0f; }
    float stability_now() const { return stab_now_; }
    float steer() const { return steer_; }
    float rpm() const { return rpm_; }
    int   gear() const { return gear_; }
    bool  shifting() const { return shift_t_ >= 0.0f; }      // a change of gear under way (the clutch out or coming in: engine/traction.h)
    bool  asleep() const { return asleep_; }
    // the shell's points (relative to origin()): never the hidden core points (Params::core_roll)
    std::vector<glm::vec3> nodes() const { return std::vector<glm::vec3>(x_.begin(), x_.begin() + std::ptrdiff_t(ns_)); }
    glm::vec3 origin() const { return org_; }
    std::vector<glm::vec3> nodes_world() const { std::vector<glm::vec3> o(x_.begin(), x_.begin() + std::ptrdiff_t(ns_)); for (auto& p : o) p += org_; return o; }
    // what touches the world: the shell's points and the round outline's (outline() above; world frame)
    std::vector<glm::vec3> contact_points_world() const;
    float core_share() const { return core_share_; }                             // (the share of the mass in the hidden core; tests)
    const Params& params() const { return P_; }

    void teleport(const glm::mat4& pose);
    void shift(glm::vec3 d);
    void impulse(glm::vec3 J, glm::vec3 at);
    // An impulse spread over the points within `radius` of `at` (as (1 - d/r)^2): a blow that crushes where
    // it lands - the cage bends there by itself (cars_collide: a car striking another).
    void local_impulse(glm::vec3 J, glm::vec3 at, float radius);
    // The cage takes the shape `local` (the car's frame) over `seconds`: its points are moved there a little
    // each substep with no speed given them (energy is not made by it), its beams take that shape's lengths.
    // A blow's dent from the damage (car_damage.cpp) - the cage's own yield alone is a few centimetres.
    void morph_to(const std::vector<glm::vec3>& local, float seconds);
    void angular_impulse(glm::vec3 L);
    // A dent (car_damage.cpp): the beams' new rest lengths and the shape the points take (the car's
    // frame) - put there at once, about the centre of mass, so the cage has no sudden stress to spring from.
    void set_shape(const std::vector<float>& rest, const std::vector<glm::vec3>& local);
    // Whether the cage bent for good since the last call; its shape then (the car's frame, as built
    // points: what the damage draws and sends) and its beams' rest lengths.
    bool take_bent(std::vector<glm::vec3>& local, std::vector<float>& rest);
    // Each point's beams' overload since the last call (metres of yield, summed) and the points (car's frame).
    bool take_overload(std::vector<float>& per_point, std::vector<glm::vec3>& local, std::vector<float>* per_beam = nullptr);      // (per_beam: the same by beam, in Params::beams' order)
    std::vector<Hit>& hits() { return hits_; }
    int trips() const { return trips_; }                                         // (wheels stopped sideways by a kerb so far; tests)
    bool wheel_held(int w) const { return w >= 0 && w < 4 && held_[w]; }       // (a wheel held against a kerb's face now; tests)

    // tests and logs
    float max_beam_strain() const;
    // what the car holds (tests): moving, its height in the gravity, its springs and its beams (J)
    float energy(bool beams = false) const;          // (beams: also ½ k dL² of the beams - not what the position-based step keeps, so left out by default)
    bool  finite() const;
    size_t body_contacts() const { return cc_.size(); }
    // the chassis' live flex (compute_flex): twist rad/m, bend m/m2, about z, the axis' height - the car's frame
    glm::vec4 flex() const { return flex_; }
    int resets() const { return resets_; }
    int watchdog() const { return watchdog_; }
    glm::vec4 debug_input() const { return glm::vec4(fwd_, brake_, hand_, drive_[2]); }

private:
    struct CContact { uint8_t node[3]; float w[3]; glm::vec3 off[3]; glm::vec3 q, n; float mu; uint32_t other; bool ground; bool body_mu; };      // (body_mu: mu is the body's grip on the ground, final - step)
    void frame();                                          // c_, R_, v_cm_, w_, Iinv_ from the points
    glm::vec3 v_at(glm::vec3 p) const { return v_cm_ + glm::cross(w_, p - c_); }
    void apply_at(int wheel, glm::vec3 dv_impulse);        // an impulse at a wheel's two points
    glm::vec3 mount_of(int wheel) const;
    void compute_flex();
    glm::vec4 flex_{0.0f};
    void substep(float h);
    void wake() { asleep_ = false; still_t_ = 0.0f; }

    Params P_;
    // the points: the shell's ns_ (P_.nodes, what the damage, the contacts and the drawn flex see), then the hidden
    // core's, one per station, each held at a fixed mix of its station's four corners (core_w_) - it follows dents,
    // adds no stiffness, and carries mass where the shell has none
    std::vector<glm::vec3> x0_, x_, v_;
    size_t ns_ = 0;
    std::vector<glm::vec4> core_w_;                        // per core point: the weights of its station's corners 0..3
    float core_share_ = 0.0f;
    void solve_core();
    float tied_m(size_t n) const;                                           // (a corner and its share of the core: the mass a push on it meets)
    void  tie_add(size_t n, glm::vec3 d, std::vector<glm::vec3>& to) const;    // (add d to the corner, its share of d to its core)
    std::vector<glm::vec3> with_core(const std::vector<glm::vec3>& shell) const;
    std::vector<float> m_, im_, rest_, rest0_;
    std::vector<float> yield_;                         // per beam: the strain it yields at (init: from the car's weight)
    std::vector<float> over_;                          // per point: the beams' overload (yield excess, m) since take_overload
    std::vector<float> over_b_;                        // per beam: the same (take_overload's per_beam)
    bool bent_ = false;
    bool crush_ = true;                                // the beams yield at a force set by the car's weight (Params::crush_g; VIBE_CAR_CRUSH=0: as before)
    static constexpr float kYieldStrain = 0.012f;
    float M_ = 1.0f;
    glm::vec3 c0_{0.0f}, c_{0.0f}, v_cm_{0.0f}, w_{0.0f};
    glm::vec3 org_{0.0f};                                // the points' origin (world): they are kept relative to it
    glm::mat3 R_{1.0f}, Iinv_{1.0f};
    glm::quat q_{1.0f, 0.0f, 0.0f, 0.0f};
    // the wheels: the two cage points each hangs on (weights), its mount in the car's frame
    int   wn_[4][2]{};
    float ww_[4][2]{};
    glm::vec3 woff_[4]{};
    Wheel wheel_[4];
    float wspin_[4]{}, wI_ = 1.0f;
    float Iw_[4]{};                                      // each wheel's inertia with the engine's on it (the flywheel)
    glm::vec3 gp_[4]{}, gn_[4]{};                          // each wheel's ground plane this step
    bool  ghit_[4]{};
    glm::vec3 gwas_[4]{}, gnwas_[4]{}, gorg_{0.0f};        // the planes of the step before (relative to gorg_): a kerb is a jump between them
    bool  ghad_[4]{};
    bool  trip_ = true;                                    // a wheel met sideways by a kerb is stopped by it (VIBE_CAR_TRIP=0: it steps up, as before)
    int   trips_ = 0;
    bool  trip_pivot_ = true;                              // ... and the foot held up as well: the car turns about it (VIBE_CAR_PIVOT=0: sideways only)
    bool  held_[4]{};                                      // a wheel that tripped: held on the road it stood on, its foot against the kerb's face (step)
    glm::vec3 held_p_[4]{}, held_n_[4]{}, held_dir_[4]{};  // (that road's plane - a world point and its normal -, the way into the face)
    glm::vec3 held_top_[4]{}, held_q_[4]{};                // (the kerb's top as met, and where the foot met the face: world points)
    float held_t_[4]{};
    bool  shove_ = true;                                   // car-to-car contacts flattened, standing faces slid along (VIBE_CAR_SHOVE=0: as before)
    bool  off_[4]{};                                    // the wheel has come off (wheel_off)
    float prev_comp_[4]{};
    // each wheel's spring (from the weight it carries, as for Jolt's vehicle): stiffness, damping, natural
    // length (the preload in it), the travel's two ends, the weight it carries at rest (N)
    float kw_[4]{}, cw_[4]{}, nat_[4]{}, maxl_[4]{}, minl_[4]{}, load0_[4]{};
    float grav_ = 9.81f, mu_ = 1.0f;
    float surf_grip_[4] = { 1, 1, 1, 1 }, surf_drag_[4] = { 0, 0, 0, 0 };
    // the brush tyre: each wheel's tyre, its slips as followed, the share of its patch that holds
    tyre::Params tp_[4];
    tyre::State  ts_[4];
    float hold_[4] = { 1, 1, 1, 1 }, stab_now_ = 0.0f;
    float abs_[4] = { 1, 1, 1, 1 };                         // ABS: the share of each wheel's brake let through
    float hand_max_ = 1e9f;                                 // the most torque the handbrake puts on a rear wheel (init: from what locks it)
    bool  declutched_ = false;                              // the handbrake has the clutch out (substep)
    std::vector<OutlinePoint> outline_;                     // the round outline (outline(P_.nodes); empty: VIBE_OLD_OUTLINE)
    // the driver and the drivetrain
    float fwd_ = 0.0f, right_ = 0.0f, brake_ = 0.0f, hand_ = 0.0f, pedal_ = 0.0f;
    bool  burnout_ = false;
    float steer_ = 0.0f, rpm_ = 800.0f, shift_t_ = -1.0f, over_t_ = 0.0f;      // (shift_t_: time since a change began, under 0 none)
    int   gear_ = 1;
    float drive_[4]{};
    // contacts of the body (held over a step)
    std::vector<CContact> cc_;
    std::vector<Contact> raw_;
    std::vector<Hit> hits_;
    bool  asleep_ = false;
    float still_t_ = 0.0f;
    glm::mat4 good_{1.0f};                                // the last pose with everything finite
    int resets_ = 0;
    int watchdog_ = 0;
    float blow_t_ = 0.0f;                               // seconds since a blow is still under 0.3: the shaking watchdog waits
    std::vector<glm::vec3> morph_;                       // the shape being taken (morph_to), and the time left
    float morph_t_ = 0.0f;
    std::vector<glm::vec3> prev_touch_;                 // where the body touched last step (the car's frame): a hit there again is not a fresh blow
    std::vector<float> dig_;                            // per shell point: how far it has dug in after a hard blow on the ground (0..1, fades over 0.4 s; body_grip_mu)
};

}  // namespace vibe::cage_car
