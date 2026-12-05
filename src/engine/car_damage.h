#pragma once
// CAR DAMAGE (2026-11-27): what a crash does to a car's body, as plain numbers - no Vulkan, no
// physics, no engine (tests/test_car_damage.cpp). The engine side is vk_engine/car_damage.cpp;
// docs/ARCHITECTURE.md "Cars: damage".
//
//   the cage     ~32 points round the body (8 stations nose to tail, 4 corners each: sill and
//                roof, left and right) joined by ~160 beams. A blow pushes the points near it in
//                (falling off as (1 - d/r)^2); a beam stretched or squeezed past its yield keeps
//                the excess for good (its rest length moves), the rest springs back - a dent.
//   the skin     every vertex of the body is bound to the three cage triangles nearest it: fixed
//                co-ordinates in each triangle's own frame. The cage bends, the triangles turn
//                and move, the vertex goes with them (and its normal turns with them).
//   marks        where a blow lands or something scrapes along: a small dent of its own (finer
//                than the cage) and scratched paint - up to kMaxMarks per car.
//   pieces       bumpers, bonnet, mirrors, doors: each has hit points; blows near it take them
//                away; under half it hangs loose, at none it comes off.
//   the wire     the whole of it in a few hundred bytes (encode / decode).
#include "engine/car_deform.h"

#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vibe::car_damage {

enum Piece : uint8_t { kFixed = 0, kDoorL = 1, kDoorR = 2, kBumperF = 3, kBumperR = 4, kBonnet = 5, kMirrorL = 6, kMirrorR = 7,
                     kBoot = 8, kWingL = 9, kWingR = 10, kPieces = 11 };      // (boot lid / tailgate, the front wings: 2026-11-27, late)
const char* piece_name(int p);
// THE WINDOWS (2026-11-28): the glass of the body split by where it is and which way it faces - the windscreen, the
// rear window (on a tailgate too), the front doors' (they go with the door), the rear side windows. They break
// by a blow near them, by a crushed roof, or shot (window_shot): the toughened ones at once, into dice; the
// windscreen (laminated) after a few. Bit w of State::windows: window w is broken.
enum Window : uint8_t { kWinFront = 0, kWinRear = 1, kWinDoorL = 2, kWinDoorR = 3, kWinSideL = 4, kWinSideR = 5, kWindows = 6 };
const char* window_name(int w);
float window_hp(int w);
// Which window a triangle of glass belongs to: its middle `c`, its normal `n` (either way), the piece it was
// cut into (piece_of). -1: none (a mirror's glass, a lamp's).
int window_of(glm::vec3 c, glm::vec3 n, int piece);
// THE WHEELS can come off (2026-11-28): a very hard blow at a wheel or its suspension. Bit kWheelBit + w of
// State::lost: wheel w (0 / 1 front left / right) is gone - the car drives on, that corner dragging.
constexpr int kWheelBit = 12;
constexpr float kWheelHp = 150.0f;
// The hit points a piece starts with (a mirror goes at a touch, a door takes a real blow).
float piece_hp(int p);

// What the rule that cuts a body into pieces needs to know about a car (the car's frame: +y up,
// front -z, +x right, metres; origin on the ground under mid-wheelbase).
struct Shape {
    glm::vec3 lo{0.0f}, hi{0.0f};      // the body mesh's bounds
    float     hull_x = 0.9f;           // half the hull's width without its mirrors (the widest collision box)
    glm::vec3 wheel[4]{};              // wheel centres (0 / 1 front left / right)
    float     wheel_r = 0.35f;
    glm::vec3 seat{-0.4f, 1.0f, 0.0f}; // the driver's eye point (car.json seat_driver)
    glm::vec3 steering_hub{-0.4f, 0.9f, -0.4f};
    float     bonnet_y = -1.0f;        // the bonnet's top (bonnet_top), < 0: none (a cab-over, a flat front)
    bool      doors = true;            // the front doors are cut out (not the open-sided jeep)
    // the boot: 0 none, 1 a lid on a deck (saloon, sports car: its top over boot_y - 0.10 and the face
    // behind the rear wheels), 2 a tailgate (the rear face above the bumper: hatchback, estate, SUV, van,
    // pickup, truck). Set by the caller from the kind.
    int       boot = 0;
    float     boot_y = -1.0f;          // the deck lid's top (boot_top)
};
// Which piece a triangle whose middle is `c` belongs to (kFixed: the body).
int piece_of(const Shape& s, glm::vec3 c);
// The bonnet's top from the body's vertices: the highest point over the middle of the car between
// the front wheels and the windscreen. -1 when that is higher than a little over the steering wheel (a flat front: no bonnet).
float bonnet_top(const Shape& s, const glm::vec3* p, size_t n);
// The boot lid's top: the highest point over the middle of the car behind the rear wheels (-1: none).
float boot_top(const Shape& s, const glm::vec3* p, size_t n);
// WHERE A PIECE IS HELD (its hinges, its latch, its mounts; the car's frame, from its box): a piece comes
// off only when these are overloaded - by a blow within kAnchorReach of one, or the cage yielding
// round one. A blow on the panel itself dents it in place. Returns how many (at most 4).
constexpr float kAnchorReach = 0.45f;
struct Pieces;
int anchors(const Pieces& pc, int piece, glm::vec3 out[4]);

// ---- the cage
struct Beam { uint8_t a = 0, b = 0; float rest0 = 1.0f, rest = 1.0f; };
struct Cage {
    std::vector<glm::vec3> rest;       // the points as built
    std::vector<glm::vec3> pos;        // ... and where they are now
    std::vector<Beam> beams;
    std::vector<std::array<uint8_t, 3>> tris;    // the skin is bound to these
    int stations = 0;
    bool valid() const { return !rest.empty() && rest.size() == pos.size(); }
};
constexpr int kStations = 8;
// A cage round the points `p` (the body's vertices): kStations stations from lo.z to hi.z, each
// the body's own width low down and at its top there. 4 x kStations points.
Cage build_cage(const glm::vec3* p, size_t n, glm::vec3 lo, glm::vec3 hi);
// A blow at `at`, pushing `depth` metres along `dir` (into the car), reaching `radius`.
void push(Cage& c, glm::vec3 at, glm::vec3 dir, float depth, float radius);
// After a push: beams strained past `yield` (a share of their length) keep the excess, the rest
// spring back. Points further than 1.6 x `radius` from `at` hold still (the blow does not move
// the car's far end). No point ends up more than kMaxDisp from where it was built.
constexpr float kYield = 0.015f, kMaxDisp = 0.60f;
void settle(Cage& c, glm::vec3 at, float radius, int iterations = 40);
float max_displacement(const Cage& c);

// ---- the skin bound to the cage
struct Frame { glm::vec3 o{0.0f}; glm::mat3 R{1.0f}; };       // a triangle's frame: R's columns along a->b, across, its normal
void frames(const Cage& c, bool rest, std::vector<Frame>& out);
struct Bind { uint8_t t[3] = { 0, 0, 0 }; float w[3] = { 1.0f, 0.0f, 0.0f }; glm::vec3 l[3]{}; };
Bind bind_vertex(const Cage& c, const std::vector<Frame>& rest_frames, glm::vec3 p);

// ---- marks: a dent of its own and scratched paint
struct Mark {
    glm::vec3 p{0.0f};                 // where (the car's frame, as built)
    glm::vec3 dir{0.0f, 0.0f, 1.0f};   // into the car
    float r = 0.2f;                    // reach
    float scratch = 0.0f;              // 0 .. 1: to the primer
    float dent = 0.0f;                // metres (2026-12-03: up to kMaxDent, with folds - car_deform.h displace; it was 9 cm at most)
    uint8_t seed = 0;                  // which folds
};
constexpr float kMaxDent = 0.36f;      // a mark's own dent at most (on top of the cage's bend)
constexpr float kDentShare = 0.75f;    // ... of car_deform::crush_depth for one blow
constexpr float kCabinCage = 0.22f;    // the cage's points round the cabin move at most this far level (the roof may still come down)
constexpr int kMaxMarks = 24;

// ---- a car's damage
struct State {
    Cage cage;
    std::vector<Mark> marks;
    float   hp[kPieces]{};
    uint16_t lost = 0;                 // bit p: piece p is gone (bits kWheelBit + w: wheel w)
    uint8_t  windows = 0;              // bit w: window w is broken
    float    win_hp[kWindows]{};
    float    wheel_hp[4]{};
    uint16_t gen = 0;                  // counts up with every change (what is drawn, what is sent)
    // SHOT (2026-12-01, shot()): tyres blown (bit w: wheel w is flat), the heat in the engine bay or the
    // fuel tank 0 .. 1 (it smokes, burns, and at 1 the car blows up: `exploded`)
    uint8_t  flat = 0;
    float    burn = 0.0f;
    bool     exploded = false;
    // THE CRUMPLE FIELD (2026-12-03, car_deform.h): the cabin's cell - set once from the car's numbers, kept by
    // reset() - and each wheel's alignment (0 / 1 front left / right), knocked by the blows near it
    car_deform::Cell  cell;
    car_deform::Align align[4]{};
    // THE GIVE (2026-12-04, round 4): the yield each cage point has taken so far (overload): the first kMountGive of it
    // costs no piece anything. Kept by the machine that runs the overload; not sent.
    std::vector<float> given;
    std::vector<float> given_beam;     // the same by beam (overload with per_beam; round 5)
    // CRASH SPECTACLE (2026-12-05, engine/car_crashfx.h): each pane's crack (0 none .. 255 a web edge to edge), where it
    // was first struck (its box's two long axes, 0 .. 255 each) and the web's seed; the engine's fire (crashfx::FireStage,
    // seconds since the first flame - under 0 smouldering -, whether it spreads to the whole car). `tumble`: the
    // engine sets it each frame (1: the car is over on its side or roof or turning over) - not sent.
    uint8_t  crack[kWindows]{};
    uint8_t  crack_uv[kWindows][2]{};
    uint8_t  crack_seed[kWindows]{};
    uint8_t  fire = 0;
    float    fire_age = 0.0f;
    bool     fire_total = false;
    float    tumble = 0.0f;
    void reset(const Cage& built);     // as new: the cage as built, full hit points, no marks
    bool loose(int p) const { return hp[p] < 0.5f * piece_hp(p); }
};
// Where each piece is (its middle, half its size), for the blows that reach it.
struct Pieces { glm::vec3 c[kPieces]{}; glm::vec3 h[kPieces]{}; bool has[kPieces]{};
                 glm::vec3 wc[kWindows]{}, wh[kWindows]{}; bool whas[kWindows]{};      // the windows' boxes (middle, half size)
                 glm::vec3 wheel[4]{}; float wheel_r = 0.0f; };                         // the wheels' centres (wheel_r 0: none)
// One contact: at `p` (the car's frame), `n_in` the way into the car, `closing` the speed the two
// meet at along it, `slide` the speed along the surface. `toughness`: 1 an ordinary car, more for
// a truck. Returns the pieces that came off with this blow (bits).
// `bend`: false when the cage is a simulated one that bends by itself (cage_car.h: its shape is read back).
uint16_t hit(State& s, const Pieces& pc, glm::vec3 p, glm::vec3 n_in, float closing, float slide, float toughness = 1.0f, bool bend = true);
// (hit also: the windows near the blow lose their strength - all but the rear window when the roof is crushed; a blow
// from above on the roof crushes it further than one elsewhere - the pillars give - kRoofCrush; a blow at a wheel
// over 8 m/s takes its strength, and at none it comes off - the bit in `lost`.)
constexpr float kRoofCrush = 2.2f;
// A bolt through window w: true when it broke with it (the windscreen holds a few).
bool window_shot(State& s, int w);

// A LASER SHOT (2026-12-01) at `p` (the car's frame), going `dir` (into the car). It scorches and dents the panel
// there (a mark, no bend of the cage), loosens a piece whose hinge or latch it lands next to, blows a tyre it lands
// on (within the wheel's radius of its centre), and heats the engine bay (the front third, toward -z) or the fuel
// tank (the rear third, low): kShotBay / kShotTank a shot (elsewhere kShotBody); at a burn of 1 the car blows up -
// every piece and window gone, two wheels off, the cage pushed out from below (`exploded`, once).
constexpr float kShotBay = 0.09f, kShotTank = 0.12f, kShotBody = 0.012f;
struct ShotOut { int tyre = -1; bool bay = false, tank = false, blew_up = false; uint16_t off = 0; };
ShotOut shot(State& s, const Pieces& pc, glm::vec3 p, glm::vec3 dir, float toughness = 1.0f);
// The whole car blows up now (shot() calls it at a burn of 1; a blast that reaches a burning car too).
uint16_t explode(State& s, const Pieces& pc);

// THE PIECES LOSE HIT POINTS BY THE CAGE'S OVERLOAD (a simulated cage: cage_car.h take_overload): each
// point's yield (metres, as take_overload counts it) past the first kMountGive it has taken in all (State::given)
// costs the pieces whose mounts are within 0.6 m of it `hp_per_m` x that. Returns the pieces that came off (bits).
constexpr float kMountGive = 1.2f;
constexpr float kHpPerMetre = 300.0f;      // (what the game passes; 600 until 2026-12-04 round 4)
// `per_beam` (the cage car's take_overload by beam, in the cage's beams' order): the beams that pass within kMountReach of a
// piece's mounts cost it, past each beam's first kBeamGive (State::given_beam) - what the game uses since round 5. Not the
// beams across the inside; most at the end that gave more; a door / lid only as far as it was pushed across its face.
constexpr float kMountReach = 0.45f, kBeamGive = 0.3f;
uint16_t overload(State& s, const Pieces& pc, const std::vector<glm::vec3>& points, const std::vector<float>& over, float hp_per_m, const std::vector<float>* per_beam = nullptr);

// A vertex of the skin where the damage puts it. `p`, `n` as built; `scratch` out: 0 .. 1.
void deform(const State& s, const std::vector<Frame>& rest_f, const std::vector<Frame>& now_f, const Bind& b,
            glm::vec3 p, glm::vec3 n, glm::vec3& out_p, glm::vec3& out_n, float& scratch);
// How far the cage has turned a wheel (toe, radians, + = toward the right): only a little - a
// crash bends the alignment mildly (at most 2 degrees).
float toe(const Cage& c, glm::vec3 wheel);

// A HARD LANDING (2026-12-03): the car's fall was stopped by `dv` m/s within a step with wheels `mask` (bit w) on
// the ground - over car_deform::kLandingKnock those wheels' arms bend (camber, a little toe). True: it changed.
// `hp_per_ms` (2026-12-05, the landing rule: car_landing.h): those wheels also lose that many hit points per m/s over
// kLandingKnock (over the toughness; a wheel keeps a quarter of its strength at least - a landing does not tear it off).
bool landing(State& s, float dv, unsigned mask, float toughness = 1.0f, float hp_per_ms = 0.0f);
// A LANDING ON A CORNER (2026-12-05, crashfx::corner_landing_cost): `vn` m/s into the ground with only the wheels in
// `mask` down (one or two) - those wheels lose strength by it, with no floor: a big one tears a wheel off. The bits
// of the wheels that came off.
uint16_t corner_landing(State& s, float vn, unsigned mask, float toughness = 1.0f);
// THE ENGINE CATCHES FIRE (crashfx: smouldering `delay` seconds first); false: it burns or has burnt already.
bool start_fire(State& s, float delay);

// ---- the wire (one car's damage; protocol 15, Session::send_car_damage; format 4 adds flat, burn, exploded;
//      format 5, 2026-12-03: a mark's dent in 2 mm steps and its seed, the wheels' alignment - 8 bytes more;
//      format 6, 2026-12-05 (protocol 41, crash spectacle): the panes' cracks, where and their seeds, the fire - 28 more)
std::vector<uint8_t> encode(const State& s, uint8_t car);
// Reads what encode wrote into `s` (whose cage must be the same car's, as built). False: not one.
bool decode(const uint8_t* d, size_t n, uint8_t& car, State& s);

}  // namespace vibe::car_damage
