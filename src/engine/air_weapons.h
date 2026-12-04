#pragma once
// THE FLOWN AIRCRAFT'S SYSTEMS AND WEAPONS: the parts that are only numbers (2026-12-04; the owner: "make
// sure we can retract gear in airplane. also mapping for controller", "how can I activate after burner",
// "make shooting and dropping bombs on the airplane possible. big bombs without parachute that create
// craters", "make anti aircraft shooting player airplane. when missile is fired show warning. red flash
// and a sound", "make possible to throw flares from airplane"). The game applies them in
// vk_engine/vehicles/air_combat.cpp; tests/test_air_weapons.cpp ("[air]"). No engine headers.
//
//   THE AFTERBURNER  burner_step: Shift held (or the controller's left stick pressed: a latch) lights it
//                    and takes the throttle to full at once; pulling the throttle back puts it out. (It
//                    was lit only while Shift was held AND the throttle stood over 95 % - from a lower
//                    throttle Shift did nothing, and the controller's sprint latch let go with the stick.)
//   FLAPS            three notches (up, take-off, landing); blown back up over kFlapsBlowUp.
//   BOMBS            free fall with the aircraft's velocity, quadratic drag (bomb_step), and where one
//                    released now lands (bomb_impact: the HUD's aiming mark).
//   THE GUN          rounds under gravity and drag (round_step); kGunRps a second.
//   A MISSILE        boost, burn-out, the air's drag; proportional navigation (pn_accel) with a lateral
//                    load limit; an infrared seeker that sees within kSeekerGimbal of its nose (seeker_sees).
//   FLARES           flare_decoy_odds: the chance that one flare draws the seeker off - by the time the
//                    missile still needs (too early it finds the aircraft again, too late it flies on into
//                    it), by aspect (looking up the tail pipe it sees the engine), the afterburner (a
//                    brighter engine) and the flare's age (it needs ~0.15 s to burn bright).
//   DAMAGE           hp 0 .. 100: what a near miss does (missile_damage), the engine's power and the
//                    controls' authority that is left, a belly landing's cost.
//   COCKPIT SOUNDS   CockpitTones: the lock tone, the missile-launch warble, the gun, clunks and pops,
//                    made in code on the audio thread.
#include <glm/glm.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace vibe::airw {

constexpr float kG = 9.81f;

// ---- the afterburner ----
struct Burner { bool latched = false; bool lit = false; };
// key_held: Shift. pad_press: the controller's button went down this frame (toggles the latch). throttle_in:
// what the player does to the throttle now (< 0 pulls it back). throttle: the throttle, set to 1 when lit.
bool burner_step(Burner& b, bool key_held, bool pad_press, float throttle_in, float& throttle);

// ---- flaps ----
constexpr float kFlapsBlowUp = 125.0f;     // m/s: faster, the flaps go up whatever is asked
constexpr float kFlapsRate = 0.35f;        // travel a second
float flaps_notch(float cmd, int dir);      // the next notch: dir +1 down, -1 up, 0 round (up, take-off, landing, up)
float flaps_step(float pos, float cmd, float speed, float dt);

// ---- bombs ----
constexpr float kBombDrag = 0.00025f;      // 1/m: dv/dt = -k |v| v (fx.cpp's bombs fall the same)
constexpr float kBombSize = 3.0f;          // spawn_explosion's size: a crater ~9.6 m across the bowl, 5.5 m deep
constexpr int   kBombs = 6;
void bomb_step(glm::vec3& p, glm::vec3& v, float dt);
struct Impact { glm::vec3 at{0.0f}; float t = 0.0f; bool hit = false; };
Impact bomb_impact(glm::vec3 p, glm::vec3 v, const std::function<float(float, float)>& ground, float dt = 1.0f / 60.0f, float max_t = 60.0f);

// ---- the gun ----
constexpr float kGunSpeed = 1030.0f;       // m/s at the muzzle (+ the aircraft's own)
constexpr float kGunRps = 50.0f;           // rounds a second
constexpr float kGunDrag = 3.5e-4f;        // 1/m
constexpr float kGunLife = 3.0f;           // s
constexpr int   kGunAmmo = 900;
void round_step(glm::vec3& p, glm::vec3& v, float dt);

// ---- a missile and its seeker ----
constexpr float kMslBoost = 270.0f;        // m/s2 while the motor burns (aa.cpp's launchers)
constexpr float kMslBurn = 7.0f;           // s
constexpr float kMslMax = 560.0f;          // m/s
constexpr float kMslMaxG = 28.0f;          // lateral load limit, g, at full speed
constexpr float kMslNav = 4.0f;            // the navigation constant
constexpr float kSeekerGimbal = 0.80f;     // rad off the nose the seeker can look
constexpr float kMslFuse = 16.0f;          // m: the proximity fuse
constexpr float kMslLife = 18.0f;          // s
struct Missile { glm::vec3 pos{0.0f}, vel{0.0f}; float t = 0.0f; };
// The acceleration proportional navigation asks for: N x closing speed x the line of sight's turn rate,
// square to the line of sight.
glm::vec3 pn_accel(glm::vec3 mpos, glm::vec3 mvel, glm::vec3 tpos, glm::vec3 tvel, float N = kMslNav);
bool seeker_sees(glm::vec3 mpos, glm::vec3 mdir, glm::vec3 tpos, float gimbal = kSeekerGimbal);
// One step: the motor, the drag, the turn (limited by the load the airframe takes at its speed). steer:
// whether it has something to steer at (tpos, tvel); without, it flies on and its nose sinks.
void missile_step(Missile& m, bool steer, glm::vec3 tpos, glm::vec3 tvel, float dt);
// The closest the missile came to the target over a step (both moving straight): the distance, and the
// share of the step at which it was.
float closest_approach(glm::vec3 m0, glm::vec3 m1, glm::vec3 t0, glm::vec3 t1, float* at = nullptr);
float time_to_go(glm::vec3 mpos, glm::vec3 mvel, glm::vec3 tpos, glm::vec3 tvel);      // s; 1e9 when opening

// ---- flares ----
constexpr int   kFlares = 60;
constexpr int   kFlaresPerPress = 2;
constexpr float kFlareLife = 4.5f;
// aspect_cos: the cosine of the angle between the aircraft's tail (-its nose) and the way to the missile
// (1: the missile is right behind it, looking up its tail pipe; -1: head on).
float flare_decoy_odds(float time_to_go, float aspect_cos, bool afterburner, float flare_age);
float salvo_odds(const float* odds, int n);     // at least one of n flares draws it: 1 - prod(1 - p)

// ---- damage ----
constexpr float kAaRoundDamage = 1.0f;     // a round of the anti-aircraft guns (3 shot a climbing aircraft down in 1.2 s: measured 2026-12-04)
constexpr float kGunOnPlane = 6.0f;        // a round of another player's gun
float missile_damage(float miss);           // hp a missile's blast takes at that miss distance (100: a kill)
float engine_power(float hp);               // the thrust that is left, 0..1
float control_power(float hp);              // the controls' authority that is left, 0..1
float belly_damage(float touch_speed);      // hp a belly landing costs at that speed
inline bool smoking(float hp) { return hp < 65.0f; }
inline bool burning(float hp) { return hp < 30.0f; }

// ---- the AA's reasons to fire at a player's aircraft ----
// A restricted place (x, z, radius m, ceiling m over the ground); flying into one makes the aircraft a
// target, as do its weapons (kHostileAfterShots s after the last shot or bomb).
struct Restricted { float x = 0.0f, z = 0.0f, r = 0.0f, top = 0.0f; };
constexpr float kHostileAfterShots = 90.0f;
bool in_restricted(glm::vec3 p, float agl, const Restricted* zones, int n, float grace = 1.0f);

// ---- the cockpit's sounds (made in code; read on the audio thread) ----
class CockpitTones {
public:
    static constexpr int kRate = 48000;
    enum Mode : int { Off = 0, Lock = 1, Launch = 2 };
    std::atomic<int>      mode{ Off };       // the warning: lock beeps, or the launch warble
    std::atomic<bool>     gun{ false };      // the gun fires
    std::atomic<uint32_t> clunks{ 0 };       // +1: a clunk (a bomb away, the gear locked)
    std::atomic<uint32_t> pops{ 0 };         // +1: a flare's pop
    std::atomic<float>    volume{ 1.0f };
    size_t read(float* out, size_t frames);
private:
    double   t_ = 0.0;
    double   ph_ = 0.0, gun_ph_ = 0.0, thump_ph_ = 0.0;
    float    gun_env_ = 0.0f, clunk_env_ = 0.0f, pop_env_ = 0.0f, lp_ = 0.0f, gun_gate_ = 0.0f;
    uint32_t clunks_seen_ = 0, pops_seen_ = 0, rng_ = 0x2545F491u;
    float    noise();
};

}  // namespace vibe::airw
