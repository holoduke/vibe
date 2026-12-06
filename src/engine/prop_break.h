#pragma once

// WHAT BREAKS BESIDE THE ROAD (2026-12-04; the owner: "make signs destructible. with car or shooting. some
// for little poles and maybe even light poles and other small objects. use proper physics and let them break").
//
// The rules, no engine types (tests: tests/test_prop_break.cpp, tag [break]); the engine's side is
// vk_engine/places/roadside_break.cpp, which finds the things (highway_furniture.cpp, race_track.cpp), drives
// the pieces in the physics and draws them.
//
//  * A KIND of breakable thing is a handful of physical numbers (Spec): the mass of the part that comes loose,
//    the energy it takes to snap or bend its post at the foot, how hard it bounces, how many bullets in its
//    post fell it, how it swings on its post.
//  * A CAR STRIKES it (car_strike): below hold_speed the car cannot pay the energy - the post stands and stops
//    the car (the physics' box does that). Above it the car pays the energy (its speed drops to v1), then
//    strikes the loose part as two bodies do (momentum kept, restitution e): the part leaves at
//    (1 + e) M / (M + m) v1, the car keeps v1 - (1 + e) m / (M + m) v1. A lamp post at 60 km/h is a big
//    hit (the car drops to ~44 km/h and is dented), a marker post costs it nothing it would feel.
//  * A SHOT (bullet 3.6 kg m/s, npc/hit_physics.h) in the post weakens it (post_hits a kind's post takes; 0 =
//    bullets never fell it); in a plate it leaves a hole and kicks the plate - it swings on its post and turns
//    about it (Swing: two damped springs); a lamp's head that is hit goes dark.
//  * THE SESSION REMEMBERS (Session): every thing that was touched has a State by its id - standing loose,
//    fallen and where it came to lie, its holes, dark - kept for the session whatever is streamed in or out,
//    so a broken sign is broken when the player comes back. The id is the same on every machine (where the
//    thing comes from and its number there), so a break is told over the network by id (Event PropBreak).

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vibe::prop_break {

enum class Kind : uint8_t { MarkerPost = 0, ReflectorPost, SignPlate, SignBoard, LampPost, CornerBoard, Bale,
                            // (2026-12-06: what stands round the dirt race track - engine/track_dress.h)
                            Cone, Barrel, StrawBale, Hoarding, FencePanel, Crate, Pallet, FlagPole, LightPole, kCount };

struct Spec {
    const char* name;
    float mass;          // kg: the part that comes loose
    float energy;        // J: to snap / bend the post at its foot (0: it stands free - a bale is only pushed)
    float e;             // restitution of the car's blow on it
    int   post_hits;     // bullets in the post that fell it (0: never)
    float bend_hz;       // its swing on the post (Hz), and how much of a swing is left after a cycle (damping)
    float twist_hz;      // its plate's turn about the post (Hz)
    float damping;       // ratio of critical damping
    float i_bend;        // kg m2 about the foot
    float i_twist;       // kg m2 of the plate about the post
    float dent_share;    // of the energy it took from the car, the share that dents the car (the rest went into the post)
};

// The numbers: real roadside hardware, rounded. A plastic delineator (1.2 m, 4 kg) bends flat; a sign on a
// 60 mm steel tube (3 m, plate 0.8 m: 14 kg) snaps at the foot for a few kJ; a large board on two posts
// (70 kg) for 15 kJ; a steel street lamp (8 m, 160 kg) breaks off its base plate for some 60 kJ -
// a car at 33 km/h has exactly that (1450 kg), so slower it stands. A track's corner board (plywood on two
// stakes) and a straw bale (250 kg, loose on the ground).
// The race track's dressing (2026-12-06): a traffic cone (3 kg), an empty oil drum (17 kg), a small straw bale
// (18 kg), a crate and a pallet stand free - a car only pushes them (a fraction of a km/h each); an advertising
// hoarding (plywood on two stakes, 1 kJ), a wooden fence panel (1.6 kJ), a flag pole (0.3 kJ) and a wooden light
// pole (5 kJ: it holds a 1450 kg car below 9.5 km/h) snap at the foot.
inline const Spec& spec(Kind k) {
    static const Spec S[int(Kind::kCount)] = {
        { "marker post",    4.0f,   150.0f, 0.20f,  3, 3.0f, 0.0f, 0.12f,   2.0f, 0.0f,  0.0f },
        { "reflector post", 4.0f,   200.0f, 0.20f,  3, 3.0f, 0.0f, 0.12f,   2.0f, 0.0f,  0.0f },
        { "sign",          14.0f,  3000.0f, 0.25f,  8, 2.4f, 3.5f, 0.06f,  61.0f, 0.45f, 0.3f },
        { "board",         70.0f, 15000.0f, 0.25f, 24, 1.6f, 0.0f, 0.08f, 300.0f, 0.0f,  0.4f },
        { "lamp post",    160.0f, 60000.0f, 0.15f,  0, 1.1f, 0.0f, 0.03f, 3400.0f, 0.0f, 0.55f },
        { "corner board",  18.0f,   800.0f, 0.20f, 10, 2.0f, 0.0f, 0.10f,  12.0f, 0.0f,  0.2f },
        { "bale",         250.0f,     0.0f, 0.05f,  0, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.05f },
        { "cone",           3.0f,     0.0f, 0.35f,  0, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.0f },
        { "barrel",        17.0f,     0.0f, 0.30f,  0, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.05f },
        { "straw bale",    18.0f,     0.0f, 0.05f,  0, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.0f },
        { "hoarding",      22.0f,  1000.0f, 0.20f, 12, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.2f },
        { "fence panel",   28.0f,  1600.0f, 0.15f, 14, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.25f },
        { "crate",         14.0f,     0.0f, 0.15f,  0, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.05f },
        { "pallet",        20.0f,     0.0f, 0.10f,  0, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.05f },
        { "flag pole",      6.0f,   300.0f, 0.20f,  4, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.0f },
        { "light pole",    45.0f,  5000.0f, 0.15f,  0, 0.0f, 0.0f, 1.00f,   0.0f, 0.0f,  0.4f },
    };
    return S[std::clamp(int(k), 0, int(Kind::kCount) - 1)];
}

// A thing that is a post to a car and a bolt (the others are a box: a board, a bale, a drum).
constexpr bool is_post(Kind k) { return k == Kind::MarkerPost || k == Kind::ReflectorPost || k == Kind::FlagPole || k == Kind::LightPole; }
// A light thing that stands free: one bullet knocks it over.
inline bool shot_knocks(Kind k) { return int(k) > int(Kind::Bale) && spec(k).energy == 0.0f && spec(k).mass < 20.0f; }

constexpr float kBullet = 3.6f;      // kg m/s: one bullet (npc/hit_physics.h bullet_impulse)

// The slowest car (mass M) that snaps it: all its energy for the post.
inline float hold_speed(Kind k, float car_mass) {
    const Spec& s = spec(k);
    return s.energy > 0.0f ? std::sqrt(2.0f * s.energy / std::max(car_mass, 1.0f)) : 0.0f;
}

struct Strike {
    bool  breaks = false;
    float car_v = 0.0f;          // the car's speed along the blow after it (m/s)
    float piece_v = 0.0f;        // the loose part's speed along the blow (m/s)
    float absorbed = 0.0f;       // J the car lost
    float dent_speed = 0.0f;     // as the speed of a blow against something solid that dents the car as much (m/s) - car_damage's hit()
};
inline Strike car_strike(Kind k, float car_mass, float closing) {
    Strike r;
    const Spec& s = spec(k);
    const float M = std::max(car_mass, 1.0f);
    if (!(closing > 0.0f) || closing <= hold_speed(k, M)) { r.car_v = closing; return r; }
    r.breaks = true;
    const float v1 = std::sqrt(std::max(0.0f, closing * closing - 2.0f * s.energy / M));
    r.piece_v = (1.0f + s.e) * M / (M + s.mass) * v1;
    r.car_v = v1 - (1.0f + s.e) * s.mass / (M + s.mass) * v1;
    r.absorbed = 0.5f * M * (closing * closing - r.car_v * r.car_v);
    r.dent_speed = std::sqrt(2.0f * s.dent_share * r.absorbed / M);
    return r;
}

// A blow on one the car can no longer snap - it had the speed to when its box was taken out of the car's way
// (clear_reach, below) and braked since: the car stops against it and pushes it over (the post bends at its
// foot as it does so), the car's closing speed spent in the post.
inline Strike car_push_over(Kind k, float car_mass, float closing) {
    Strike r;
    const float M = std::max(car_mass, 1.0f);
    r.breaks = true;
    r.car_v = 0.0f;
    r.piece_v = std::min(0.6f, std::max(closing, 0.0f));
    r.absorbed = 0.5f * M * closing * closing;
    r.dent_speed = std::sqrt(2.0f * spec(k).dent_share * r.absorbed / M);
    return r;
}

// A car meets a piece that LIES LOOSE (it fell before and came to rest, or still rolls): two bodies, nothing to snap -
// the piece is knocked on, the car pays its momentum (2026-12-06: a car drove through what lay on the track).
inline Strike car_knock(Kind k, float car_mass, float closing) {
    Strike r;
    const Spec& s = spec(k);
    const float M = std::max(car_mass, 1.0f);
    if (!(closing > 0.0f)) return r;
    r.breaks = true;
    r.piece_v = (1.0f + s.e) * M / (M + s.mass) * closing;
    r.car_v = closing - (1.0f + s.e) * s.mass / (M + s.mass) * closing;
    r.absorbed = 0.5f * M * (closing * closing - r.car_v * r.car_v);
    r.dent_speed = std::sqrt(2.0f * s.dent_share * r.absorbed / M);
    return r;
}

// HOW FAR AHEAD A CAR MUST SEE IT (2026-12-05; the owner: "signs when hitting it makes the car almost stop"). A
// breakable thing's box stands in the car's obstacles (a slow car is stopped by it); a car fast enough to snap it
// must never meet that box, or the box stops it dead and the break comes after. The break was decided at the end
// of a frame, 2.5 of THAT frame's length ahead - but the next frame's physics runs as long as the frame that is
// being finished took, up to its cap (kMaxTicksPerFrame + 1 ticks of 1/120 s: game_loop.cpp): a hitch of 40 ms at
// the wrong moment (streaming, the break of the thing before) and the car met the box at full speed. So the box
// is taken out of the car's way at the distance the car can go in the longest next frame, plus what the cage's
// contact query sees ahead of a step (physics_world.cpp: (v + 5) x step x 1.5) and a margin; the blow itself is
// dealt when the car really reaches it.
constexpr float kPhysTick = 1.0f / 120.0f;
constexpr int   kMaxTicksNext = 7;          // (game_loop.cpp kMaxTicksPerFrame + 1)
inline float clear_reach(float speed) {
    const float v = std::max(speed, 0.0f);
    return v * kPhysTick * float(kMaxTicksNext) + (v + 5.0f) * kPhysTick * 1.5f + 0.15f;
}

// The loose part's spin when the blow lands under its middle: a pole struck at the bumper turns its top back
// over the car. `com_h`, `hit_h` above the foot, `len` its length; a share of the free rod's spin (the post
// is not struck in an instant). Radians a second about the axis up x n.
inline float strike_spin(Kind k, float piece_v, float com_h, float hit_h, float len) {
    const Spec& s = spec(k);
    const float I = s.mass * len * len / 12.0f;
    return I > 0.0f ? 0.5f * s.mass * piece_v * (com_h - hit_h) / I : 0.0f;
}

// ---- the swing on the post: bend (two angles about the foot, x and z of the thing's own frame) and twist
struct Swing { glm::vec2 a{0.0f}, w{0.0f}; float t = 0.0f, tw = 0.0f; };
// an angular impulse (kg m2/s): `bend` about the thing's own x and z at the foot, `twist` about the post
inline void swing_kick(Swing& sw, Kind k, glm::vec2 bend, float twist) {
    const Spec& s = spec(k);
    if (s.i_bend > 0.0f) sw.w += bend / s.i_bend;
    if (s.i_twist > 0.0f) sw.tw += twist / s.i_twist;
}
inline void swing_step(Swing& sw, Kind k, float dt) {
    const Spec& s = spec(k);
    const float wb = 6.2831853f * s.bend_hz, wt = 6.2831853f * s.twist_hz;
    // (semi-implicit Euler in steps of at most 4 ms: stable to 40 Hz)
    const int n = std::max(1, int(std::ceil(dt / 0.004f)));
    const float h = dt / float(n);
    for (int i = 0; i < n; ++i) {
        sw.w += (-wb * wb * sw.a - 2.0f * s.damping * wb * sw.w) * h; sw.a += sw.w * h;
        sw.tw += (-wt * wt * sw.t - 2.0f * s.damping * wt * sw.tw) * h; sw.t += sw.tw * h;
    }
    if (wb <= 0.0f) { sw.a = glm::vec2(0.0f); sw.w = glm::vec2(0.0f); }
    if (wt <= 0.0f) { sw.t = 0.0f; sw.tw = 0.0f; }
}
inline bool swing_still(const Swing& sw) {
    return std::abs(sw.a.x) + std::abs(sw.a.y) + std::abs(sw.t) < 2e-4f && std::abs(sw.w.x) + std::abs(sw.w.y) + std::abs(sw.tw) < 2e-3f;
}

// ---- what the session keeps of one thing
enum class Phase : uint8_t { Intact = 0, Loose = 1, Fallen = 2 };
struct Hole { glm::vec3 p{0.0f}, n{0.0f, 0.0f, 1.0f}; };     // in the thing's own frame: where, and the face it went in by
constexpr size_t kMaxHoles = 40;
struct State {
    Phase phase = Phase::Intact;
    float post = 0.0f;              // bullets in the post so far
    bool  dark = false;             // a lamp whose head was shot or that fell
    Swing swing;
    glm::vec2 lean{0.0f};           // bent for good (rad): the shots it took
    bool  rest_known = false;       // fallen and come to rest: where (the thing's frame in the world, home coordinates)
    glm::vec3 rest_p{0.0f}; glm::quat rest_q{1.0f, 0.0f, 0.0f, 0.0f};
    std::vector<Hole> holes;
    uint32_t rev = 0;               // counts what changes its mesh (holes, the fall)
};

// Which shot did what.
struct ShotOut { bool falls = false, dark = false, hole = false; };
// A bullet at `h` m above its foot, in the post (on_post) or the plate / head.
inline ShotOut shot(State& st, Kind k, bool on_post, bool on_head = false) {
    ShotOut o;
    const Spec& s = spec(k);
    if (st.phase == Phase::Fallen) { o.hole = !on_post; return o; }
    if (k == Kind::LampPost && on_head && !st.dark) { st.dark = true; o.dark = true; return o; }
    if (on_post) {
        st.post += 1.0f;
        if (s.post_hits > 0 && st.post >= float(s.post_hits)) o.falls = true;
        // (each one bends it a little for good - a post that took bullets leans)
        return o;
    }
    // (the track's dressing, 2026-12-06: a light loose thing is knocked over by one bullet; a hoarding's or a fence
    //  panel's wood is weakened by each as a post is - no steel plate's hole in them)
    if (shot_knocks(k)) { o.falls = true; return o; }
    if (k == Kind::Hoarding || k == Kind::FencePanel) { st.post += 1.0f; if (st.post >= float(s.post_hits)) o.falls = true; return o; }
    o.hole = int(k) < int(Kind::Bale) && k != Kind::LampPost;
    return o;
}

// ---- ids: where a thing comes from and its number there - the same on every machine
enum class Source : uint8_t { RoadSign = 1, StopSign = 2, Lamp = 3, Reflector = 4, TrackPost = 5, TrackBoard = 6, TrackBale = 7 };
constexpr uint32_t make_id(Source s, uint32_t index) { return (uint32_t(s) << 24) | (index & 0xFFFFFFu); }
constexpr Source source_of(uint32_t id) { return Source(id >> 24); }
constexpr uint32_t index_of(uint32_t id) { return id & 0xFFFFFFu; }

class Session {
public:
    // (nullptr: never touched - intact)
    const State* find(uint32_t id) const { auto it = map_.find(id); return it == map_.end() ? nullptr : &it->second; }
    State& at(uint32_t id) { return map_[id]; }
    Phase phase(uint32_t id) const { const State* s = find(id); return s ? s->phase : Phase::Intact; }
    bool dark(uint32_t id) const { const State* s = find(id); return s && (s->dark || s->phase == Phase::Fallen); }
    // Drawn with the rest of the roadside (not as a piece of its own)?
    bool standing_whole(uint32_t id) const { return phase(id) == Phase::Intact; }
    // It fell: true the first time (a second word of the same - another machine's - is nothing new)
    bool fall(uint32_t id) { State& s = map_[id]; if (s.phase == Phase::Fallen) return false; s.phase = Phase::Fallen; s.dark = true; ++s.rev; ++gen_; return true; }
    bool loosen(uint32_t id) { State& s = map_[id]; if (s.phase != Phase::Intact) return false; s.phase = Phase::Loose; ++gen_; return true; }
    void rest(uint32_t id, glm::vec3 p, glm::quat q) { State& s = map_[id]; s.rest_known = true; s.rest_p = p; s.rest_q = q; }
    void add_hole(uint32_t id, Hole h) { State& s = map_[id]; if (s.holes.size() >= kMaxHoles) s.holes.erase(s.holes.begin()); s.holes.push_back(h); ++s.rev; }
    uint32_t gen() const { return gen_; }            // counts the changes of what stands whole (the roadside's meshes are made again)
    void bump() { ++gen_; }
    size_t size() const { return map_.size(); }
    size_t fallen() const { size_t n = 0; for (const auto& kv : map_) n += kv.second.phase == Phase::Fallen; return n; }
    template <class F> void each(F f) const { for (const auto& kv : map_) f(kv.first, kv.second); }
    void clear() { map_.clear(); cleared_.clear(); ++gen_; }
    // A car fast enough to snap it is about to (clear_reach): its box is out of the cars' obstacles until it falls or
    // the car goes another way. Whatever hands its box to a car asks solid_for_cars (hw_rail_boxes, track_boxes).
    void set_car_clear(uint32_t id, bool on) {
        auto it = std::find(cleared_.begin(), cleared_.end(), id);
        if (on && it == cleared_.end()) cleared_.push_back(id);
        if (!on && it != cleared_.end()) cleared_.erase(it);
    }
    bool car_clear(uint32_t id) const { return std::find(cleared_.begin(), cleared_.end(), id) != cleared_.end(); }
    const std::vector<uint32_t>& car_cleared() const { return cleared_; }
    bool solid_for_cars(uint32_t id) const { return phase(id) != Phase::Fallen && !car_clear(id); }
private:
    std::unordered_map<uint32_t, State> map_;
    std::vector<uint32_t> cleared_;
    uint32_t gen_ = 0;
};
// The game's one session (the tests make their own).
inline Session& session() { static Session s; return s; }
// What a worker that makes the roadside's meshes reads (highway_furniture.cpp hw_build_async): a copy of the session
// taken on the main thread, which alone changes it. On any other thread: the game's session.
inline thread_local const Session* t_session_view = nullptr;
inline const Session& session_read() { return t_session_view ? *t_session_view : session(); }

// ---- on the network (Event PropBreak): what fell, how it left. Five floats and the id.
struct Told { uint32_t id = 0; glm::vec3 v{0.0f}; glm::vec3 spin{0.0f}; uint8_t why = 0; };     // why: 0 a car, 1 shots, 2 a blast, 3 a lamp shot dark
inline void pack(const Told& t, uint32_t& to, float a[3], float b[3], float& v) {
    to = t.id; a[0] = t.v.x; a[1] = t.v.y; a[2] = t.v.z; b[0] = t.spin.x; b[1] = t.spin.y; b[2] = t.spin.z; v = float(t.why);
}
inline bool unpack(uint32_t to, const float a[3], const float b[3], float v, Told& t) {
    const Source s = source_of(to);
    if (uint8_t(s) < 1 || uint8_t(s) > 7 || !(v >= 0.0f && v <= 3.0f)) return false;
    for (int k = 0; k < 3; ++k) if (!(std::abs(a[k]) < 200.0f) || !(std::abs(b[k]) < 200.0f)) return false;
    t.id = to; t.v = glm::vec3(a[0], a[1], a[2]); t.spin = glm::vec3(b[0], b[1], b[2]); t.why = uint8_t(v);
    return true;
}

}  // namespace vibe::prop_break
