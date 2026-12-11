// The people and cars that live at the service station and on the coast highway.
//
// What they do is the NPC engine's business (src/npc: no drawing, no physics, no network in
// it). This file gives it its site and its road, steps it, and shows what it says:
//   * people as the soldiers other players are - the same animator, skinned mesh and draw
//     (multiplayer.cpp mp_pose_avatars is the pattern) - walking, standing, or sitting with the
//     animator's seat pose. Only the nearest are posed and drawn: the frame has a bone palette
//     for 48 bodies in all (kSkinCharacters), shared with the players and the fallen.
//   * cars as cars without physics (jeep.cpp npc_cars_place: a body matrix and rolling wheels,
//     as another machine's car is shown).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/npc_dying.h"
#include "anim/character_animator.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/highway.h"
#include "engine/lying_pose.h"
#include "engine/platform_carry.h"
#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/works_depot.h"
#include "engine/power_station.h"
namespace vibe { glm::vec3 places_origin_power(); }      // (power_station.cpp)
namespace vibe { extern thread_local const glm::mat4* t_lying_log; }      // (VIBE_LOG_LYING: player_body.cpp)
#include "engine/world_places.h"
#include "engine/place_package.h"
#include "engine/resource.h"
#include "engine/spotting.h"
#include "engine/mall_park.h"
#include "engine/place_marks.h"
#include "engine/residential.h"
#include "engine/beach.h"
#include "npc/beach_cars.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/net/net_anim.h"
#include "engine/terrain.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"
#include "anim/anim_lod.h"
#include "engine/vk_engine/state/people.h"
#include "engine/vk_engine/state/sway.h"
#include "engine/vk_engine/state/car_damage.h"     // (THE CROWD: a crash heard - CarDamageState::crash_seq)
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/glass_synth.h"
#include "engine/loop_time.h"
#include "engine/scream_synth.h"
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>
#include "npc/npc.h"
#include "npc/armed.h"
#include "npc/cost.h"
#include "npc/brain.h"
#include "npc/road_table.h"
#include "npc/foot_height.h"
#include "npc/hit_physics.h"
#include "engine/vk_engine/ground_close.h"
#include "engine/vk_engine/npc_anim_log.h"
#include "engine/vk_engine/people/limb_world.h"
#include "engine/vk_engine/people/talk_arms_log.h"
#include "engine/talk_calm.h"
#include "anim/limb_guard.h"
#include "engine/held_muzzle.h"
#include "engine/npc_future.h"                         // (the NPC bodies' way ahead: THE WAY AHEAD FOR THE BODY)

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string>

#include "engine/vk_engine/state/beach_party.h"      // (the beach bar's evening: the beat its dancers follow)
#include "engine/bar_crowd.h"                         // (the bar's crowd: dance clips on the beat, groups that talk)
#include "engine/vk_engine/state/talk.h"              // (the person talked to: people/talk.cpp)
#include "engine/beach_dress.h"                       // (a beach guest's clothes on the way home)

namespace vibe {

static float g_npc_hours = 12.0f;                     // (the hour the NPC world was told last: npc_tick)
// (DRESSED FOR THE WAY HOME, npc_pose: each beach day guest's state by view number, and the look byte it is for - -1 none)
static beachdress::State g_bd_state[npc::kMaxViews];
static int16_t g_bd_look[npc::kMaxViews];
[[maybe_unused]] static const bool g_bd_init = [] { std::fill(std::begin(g_bd_look), std::end(g_bd_look), int16_t(-1)); return true; }();

bool wanted_npc_aim(int view, glm::vec3& at);      // (people/wanted_world.cpp: an armed person who fires aims there)
bool beach_sound_place(glm::vec3& p);                                                                    // (places/beach.cpp)
void beach_music_tick(WorldSound* ws, bool there, glm::vec3 place, glm::vec3 eye, float hours, float fair, double session_s, float dt);   // (places/beach_music.cpp)


void road_fit_log(const std::vector<npc::View>& views);      // (medic_world.cpp: VIBE_LOG_ROADFIT)
void views_overlap_check(const std::vector<npc::View>& views, glm::vec3 eye);      // (vehicle_space_world.cpp: VIBE_LOG_OVERLAP_DRAWN)
bool airfield_staff_lane_off();      // (places/gates.cpp: VIBE_NO_STAFF_LANE)

// THE FACES (2026-11-29, the owner: "fix faces as well. we need at least 20 emotions"). A face had
// a blink, eyes that look and a jaw that drops when hit. Now it has an expression: one of the
// 22 below, chosen every several seconds by what its owner is doing, eased from the last. An
// expression is eight numbers: five shape the mouth, the cheeks and the brows' inner ends in
// the vertex shader (cube_skin.vert: the head's rest pose reshaped round landmarks every face
// shares), three go to the face's bones (jaw, brows, lids: CharacterAnimationInput face_*).
//   smile (-1 mouth corners down .. 1 up), wide (-1 pursed .. 1 stretched), furrow (-1 the inner
//   brows up: worry .. 1 down and together: anger), cheek (0 .. 1 raised), nose (0 .. 1 wrinkled,
//   the upper lip lifted), jaw (radians open), brow (-1 .. 1 raised), lid (-1 wide .. 1 nearly shut)
// VIBE_NPC_FACE=<n>: everybody wears expression n (to look at them).
namespace {
struct Emotion { const char* name; float smile, wide, furrow, cheek, nose, jaw, brow, lid; };
constexpr Emotion kEmotions[] = {
    { "neutral",     0.00f,  0.00f,  0.00f, 0.0f, 0.0f, 0.00f,  0.0f,  0.00f },
    { "content",     0.28f,  0.05f,  0.00f, 0.2f, 0.0f, 0.00f,  0.1f,  0.05f },
    { "happy",       0.65f,  0.20f,  0.00f, 0.6f, 0.0f, 0.02f,  0.2f,  0.18f },
    { "laughing",    1.00f,  0.45f,  0.00f, 1.0f, 0.2f, 0.24f,  0.3f,  0.40f },
    { "amused",      0.42f,  0.00f,  0.00f, 0.3f, 0.0f, 0.00f,  0.4f,  0.10f },
    { "sad",        -0.65f, -0.10f, -0.80f, 0.0f, 0.0f, 0.00f,  0.0f,  0.25f },
    { "grieving",   -1.00f,  0.10f, -1.00f, 0.4f, 0.1f, 0.08f,  0.0f,  0.45f },
    { "angry",      -0.35f, -0.15f,  1.00f, 0.1f, 0.4f, 0.00f, -0.5f,  0.28f },
    { "furious",    -0.20f,  0.35f,  1.00f, 0.3f, 1.0f, 0.18f, -0.7f,  0.12f },
    { "surprised",   0.00f, -0.10f, -0.20f, 0.0f, 0.0f, 0.20f,  1.0f, -1.00f },
    { "afraid",     -0.30f,  0.55f, -0.70f, 0.0f, 0.0f, 0.10f,  0.8f, -1.00f },
    { "disgusted",  -0.45f, -0.05f,  0.50f, 0.3f, 1.0f, 0.02f, -0.3f,  0.32f },
    { "scornful",   -0.20f, -0.20f,  0.20f, 0.0f, 0.5f, 0.00f,  0.3f,  0.35f },
    { "bored",      -0.15f,  0.00f,  0.00f, 0.0f, 0.0f, 0.00f, -0.2f,  0.48f },
    { "tired",      -0.10f,  0.00f, -0.20f, 0.0f, 0.0f, 0.04f, -0.3f,  0.68f },
    { "focused",    -0.05f, -0.15f,  0.45f, 0.0f, 0.0f, 0.00f, -0.2f,  0.20f },
    { "worried",    -0.28f,  0.00f, -0.75f, 0.0f, 0.0f, 0.00f,  0.3f,  0.00f },
    { "in pain",    -0.30f,  0.55f,  0.85f, 0.9f, 0.6f, 0.10f, -0.4f,  0.80f },
    { "suspicious", -0.10f, -0.10f,  0.50f, 0.2f, 0.1f, 0.00f, -0.3f,  0.50f },
    { "proud",       0.30f,  0.00f,  0.00f, 0.1f, 0.0f, 0.00f,  0.3f,  0.12f },
    { "pensive",    -0.05f, -0.55f,  0.20f, 0.0f, 0.0f, 0.00f,  0.1f,  0.10f },
    { "shouting",   -0.10f,  0.35f,  0.60f, 0.2f, 0.3f, 0.36f, -0.2f,  0.00f },
};
constexpr int kEmotionN = int(sizeof(kEmotions) / sizeof(kEmotions[0]));
enum { kENeutral, kEContent, kEHappy, kELaughing, kEAmused, kESad, kEGrieving, kEAngry, kEFurious, kESurprised, kEAfraid, kEDisgusted,
       kEScornful, kEBored, kETired, kEFocused, kEWorried, kEPain, kESuspicious, kEProud, kEPensive, kEShouting };

// Which expression somebody wears now: by what they are doing, a new one every 5 - 11 s (each at
// moments of their own).
int npc_emotion(const npc::View& v, uint32_t id, double now, bool player_close) {
    static const int kForce = std::getenv("VIBE_NPC_FACE") ? std::atoi(std::getenv("VIBE_NPC_FACE")) : -1;
    if (kForce >= 0) return kForce % kEmotionN;
    const double period = 5.0 + double(id % 7u);
    const uint32_t slot = uint32_t((now + double(id) * 2.3) / period);
    uint32_t h = (slot * 2654435761u) ^ (id * 2246822519u); h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    auto pick = [&](std::initializer_list<int> l) { return *(l.begin() + (h >> 8) % uint32_t(l.size())); };
    const npc::Dress dress = npc::Dress((v.look >> 4) & 7u);
    if (v.act == npc::Act::CarExit || v.act == npc::Act::CarEnter) return kEFocused;
    // (THE CROWD: frightened faces - running, hiding, startled; round a body, shocked)
    switch (npc::mood_of(v.mood)) {
    case npc::Mood::Flee: return pick({ kEShouting, kEWorried, kEPain, kESurprised });
    case npc::Mood::Hide: return pick({ kEWorried, kEPain, kEWorried });
    case npc::Mood::Alert: return pick({ kESurprised, kEWorried, kESuspicious });
    case npc::Mood::Gather: return pick({ kEWorried, kESurprised, kEPensive, kEDisgusted, kEWorried });
    default: break;
    }
    if (v.pose == npc::Pose::Run) return pick({ kEFocused, kETired, kEFocused, kEPain });
    if (v.pose == npc::Pose::Drive) return pick({ kENeutral, kEFocused, kEBored, kEContent });
    if (v.pose == npc::Pose::Sit && (v.style == 1 || v.style == 2 || v.style == 3)) return pick({ kEContent, kEHappy, kELaughing, kEAmused, kENeutral, kESurprised, kEPensive, kEHappy });
    if (v.pose == npc::Pose::Sit && v.style == 4) return pick({ kEFocused, kEFocused, kENeutral, kEBored, kETired, kEPensive, kEWorried });
    if (v.pose == npc::Pose::Sit) return pick({ kENeutral, kEBored, kETired, kEPensive, kEContent });
    if (v.pose == npc::Pose::Work) return pick({ kEFocused, kEFocused, kENeutral, kEDisgusted, kETired });
    if (v.pose == npc::Pose::Stand && v.style == 6) return pick({ kEContent, kEHappy, kELaughing, kEAmused, kEProud, kESurprised, kEScornful, kEWorried, kEAngry, kENeutral });
    if (v.pose == npc::Pose::Stand && v.style == 5) return pick({ kEFocused, kEShouting, kEProud, kEAngry });
    if (v.pose == npc::Pose::Stand && v.style == 13) return pick({ kEHappy, kELaughing, kEContent, kEHappy, kEAmused, kEProud });      // (dancing at the beach bar)
    if (v.pose == npc::Pose::Stand && v.style == 8) return pick({ kEFocused, kEPain, kETired });               // (the drill squad)
    if (dress == npc::Dress::Soldier) return player_close ? pick({ kESuspicious, kENeutral, kEFocused }) : pick({ kENeutral, kEBored, kEFocused, kESuspicious });
    if (player_close) return pick({ kEContent, kESurprised, kEAmused, kENeutral, kESuspicious, kEHappy });
    if (v.pose == npc::Pose::Walk) return pick({ kENeutral, kEContent, kEPensive, kEBored, kEWorried, kENeutral });
    return pick({ kENeutral, kEContent, kEBored, kEPensive, kESad });
}

// Eases an avatar's face toward an expression and packs the mouth's part for the shader: four
// values of 6 bits (smile, wide, furrow as -1 .. 1; cheek and nose as 3 bits each), plus 1.
inline float face_pack_of(float smile, float wide, float furrow, float cheek, float nose) {
    auto s6 = [](float x) { return float(int(std::clamp(x * 0.5f + 0.5f, 0.0f, 1.0f) * 63.0f + 0.5f)); };
    auto u3 = [](float x) { return float(int(std::clamp(x, 0.0f, 1.0f) * 7.0f + 0.5f)); };
    return 1.0f + s6(smile) + 64.0f * s6(wide) + 4096.0f * s6(furrow) + 262144.0f * (u3(cheek) + 8.0f * u3(nose));
}
template <class Av> void face_toward(Av& a, const Emotion& e, float dt) {
    const float want[8] = { e.smile, e.wide, e.furrow, e.cheek, e.nose, e.jaw, e.brow, e.lid };
    const float k = 1.0f - std::exp(-dt / 0.28f);
    for (int i = 0; i < 8; ++i) a.face[i] += (want[i] - a.face[i]) * k;
    a.face_pack = face_pack_of(a.face[0], a.face[1], a.face[2], a.face[3], a.face[4]);
}
// (the talk's moods are named by game/dialog.h kMoods, in this table's order)
static_assert(kEmotionN == game::dialog::kMoodN, "game/dialog.h kMoods follows kEmotions");
}


std::vector<place_marks::Mark> place_marks_read(const char* uri, glm::vec3 base);      // (places/crossings.cpp)
std::vector<std::vector<glm::vec3>> mall_bus_routes();                                  // (places/crossings.cpp)

namespace {
constexpr int   kNpcBodies = 40;           // posed and drawn at most (of the 48 a frame can skin; 28 until the pavilion and the pad had people)
constexpr float kNpcBodyReach = 150.0f;    // metres from the eye
constexpr float kNpcCarBodyReach = 90.0f; // ... for those who sit in a car

// THE COMMUTERS' ROADS (npc/commute.h; npc.h CommuteSetup): the south highway's two lanes, the interchange's
// four ramps, the side road to the tower and its T junction, the tower's car park (its circulation, aisles,
// bays and the walk to the lobby - tools/tower/make_tower.py site()), the airfield's road to the coast road
// and its mouth, the service station's ways (the site's own paths). The course is the NPC world's road.
glm::vec2 cm_h(glm::vec2 a, glm::vec2 ta, glm::vec2 b, glm::vec2 tb, float x) {
    const float len = glm::distance(a, b), x2 = x * x, x3 = x2 * x;
    return (2.0f * x3 - 3.0f * x2 + 1.0f) * a + (x3 - 2.0f * x2 + x) * glm::normalize(ta) * len + (-2.0f * x3 + 3.0f * x2) * b + (x3 - x2) * glm::normalize(tb) * len;
}
void cm_curve(std::vector<glm::vec3>& out, glm::vec2 b, glm::vec2 tb, float y) {
    const glm::vec2 a(out.back().x, out.back().z);
    const glm::vec2 ta = glm::normalize(a - glm::vec2(out[out.size() - 2].x, out[out.size() - 2].z));
    const int n = std::max(4, int(glm::distance(a, b) / 1.5f));
    for (int i = 1; i <= n; ++i) { const glm::vec2 q = cm_h(a, ta, b, tb, float(i) / float(n)); out.push_back(glm::vec3(q.x, y, q.y)); }
}
// A lane beside a centre line: `off` metres right of the way it is driven (rev: against the points' order).
std::vector<glm::vec3> cm_lane(const std::vector<glm::vec3>& C, float off, bool rev, float drop) {
    std::vector<glm::vec3> out;
    const size_t n = C.size();
    for (size_t k = 0; k < n; ++k) {
        const size_t i = rev ? n - 1 - k : k;
        const size_t a = rev ? std::min(i + 1, n - 1) : (i ? i - 1 : 0), b = rev ? (i ? i - 1 : 0) : std::min(i + 1, n - 1);
        glm::vec2 t(C[b].x - C[a].x, C[b].z - C[a].z);
        if (glm::dot(t, t) < 1e-8f) continue;
        t = glm::normalize(t);
        out.push_back(C[i] + glm::vec3(-t.y, 0.0f, t.x) * off - glm::vec3(0.0f, drop, 0.0f));
    }
    return out;
}
// A point of a lane `u` metres from its start (and the way it runs there).
glm::vec3 cm_at(const std::vector<glm::vec3>& L, float u, glm::vec2& t) {
    for (size_t i = 1; i < L.size(); ++i) {
        const float l = glm::distance(glm::vec2(L[i].x, L[i].z), glm::vec2(L[i - 1].x, L[i - 1].z));
        if (u <= l || i + 1 == L.size()) { t = glm::normalize(glm::vec2(L[i].x - L[i - 1].x, L[i].z - L[i - 1].z)); return glm::mix(L[i - 1], L[i], std::clamp(u / std::max(l, 1e-4f), 0.0f, 1.0f)); }
        u -= l;
    }
    t = glm::vec2(0.0f, -1.0f); return L.empty() ? glm::vec3(0.0f) : L.back();
}
float cm_u_near(const std::vector<glm::vec3>& L, glm::vec2 q) {
    float u = 0.0f, bu = 0.0f, bd = 1e30f;
    for (size_t i = 0; i < L.size(); ++i) {
        if (i) u += glm::distance(glm::vec2(L[i].x, L[i].z), glm::vec2(L[i - 1].x, L[i - 1].z));
        const float d = glm::distance(glm::vec2(L[i].x, L[i].z), q);
        if (d < bd) { bd = d; bu = u; }
    }
    return bu;
}
// A connector: from lane A at ua to lane B at ub (a turn, a mouth).
std::vector<glm::vec3> cm_join(const std::vector<glm::vec3>& A, float ua, const std::vector<glm::vec3>& B, float ub) {
    glm::vec2 ta, tb; const glm::vec3 a = cm_at(A, ua, ta), b = cm_at(B, ub, tb);
    std::vector<glm::vec3> out;
    const int n = std::max(6, int(glm::distance(glm::vec2(a.x, a.z), glm::vec2(b.x, b.z)) / 1.5f));
    for (int i = 0; i <= n; ++i) {
        const float x = float(i) / float(n);
        const glm::vec2 q = cm_h(glm::vec2(a.x, a.z), ta, glm::vec2(b.x, b.z), tb, x);
        out.push_back(glm::vec3(q.x, glm::mix(a.y, b.y, x), q.y));
    }
    return out;
}
// A TURN at a T (2026-12-01, "cars go through the terrain at the intersection": the Hermite connector above, from
// 16 m before the T to 9 m into the side road, cut the inner corner by ~3 m over the verge). The two lanes' lines meet
// at C; the turn is a quadratic Bezier cornered at C from `l_in` metres before it on lane A to `l_out` after it on lane
// B - it stays inside the triangle of the two lanes and the chord, so short legs keep it on the paving (a right turn,
// whose inner corner is near, ~7 m; a left turn ~12 m). C: where lane B's first piece (`b_first`) or else lane A's
// last piece, carried on as a line, crosses the other lane.
std::vector<glm::vec3> cm_corner(const std::vector<glm::vec3>& A, const std::vector<glm::vec3>& B, bool b_first, float l_in, float l_out) {
    auto xz2 = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
    const std::vector<glm::vec3>& L = b_first ? A : B;                       // (the lane crossed)
    const glm::vec2 p = b_first ? xz2(B[0]) : xz2(A.back());
    const glm::vec2 d = glm::normalize(b_first ? xz2(B[1]) - xz2(B[0]) : xz2(A.back()) - xz2(A[A.size() - 2]));
    float u = 0.0f, uc = -1.0f, best = 1e30f;
    for (size_t i = 1; i < L.size(); ++i) {
        const glm::vec2 a = xz2(L[i - 1]), e = xz2(L[i]) - a;
        const float l = glm::length(e), den = e.x * d.y - e.y * d.x;
        if (std::abs(den) > 1e-6f) {
            const float t = ((p.x - a.x) * d.y - (p.y - a.y) * d.x) / den;      // (a + e t on the line p + d s)
            if (t >= 0.0f && t <= 1.0f) {
                const float s = glm::dot(a + e * t - p, d);
                if (std::abs(s) < best) { best = std::abs(s); uc = u + t * l; }
            }
        }
        u += l;
    }
    if (uc < 0.0f) return {};
    glm::vec2 tc; const glm::vec3 C = cm_at(L, uc, tc);
    glm::vec3 a, b; glm::vec2 t;
    float la = 0.0f; for (size_t i = 1; i < A.size(); ++i) la += glm::distance(xz2(A[i]), xz2(A[i - 1]));
    if (b_first) { a = cm_at(A, std::max(uc - l_in, 0.0f), t); b = cm_at(B, std::max(l_out - glm::distance(xz2(C), xz2(B[0])), 0.0f), t); }
    else { a = cm_at(A, std::max(la - (l_in - glm::distance(xz2(C), xz2(A.back()))), 0.0f), t); b = cm_at(B, uc + l_out, t); }
    std::vector<glm::vec3> out;
    const int n = std::max(6, int((glm::distance(a, C) + glm::distance(C, b)) / 1.5f));
    for (int i = 0; i <= n; ++i) {
        const float x = float(i) / float(n);
        out.push_back((1.0f - x) * (1.0f - x) * a + 2.0f * x * (1.0f - x) * C + x * x * b);
    }
    return out;
}
npc::CommuteSetup commute_setup(float wl, bool with_station, bool with_shore) {
    npc::CommuteSetup S;
    auto add = [&](const char* name, std::vector<glm::vec3> pts, float v, bool minor, bool attach) {
        npc::CommuteLane L; L.name = name; L.pts = std::move(pts); L.v_max = v; L.minor = minor; L.attach = attach;
        S.lanes.push_back(std::move(L)); return int(S.lanes.size()) - 1;
    };
    float len = 0.0f, lo = 0.0f, hi = 0.0f, steep = 0.0f; int bl = -1;
    if (!highway::south_highway(len, lo, hi, steep, bl) || highway::tower_road_line() < 0) return S;
    const std::vector<glm::vec3>& B = highway::line_points(bl);
    const std::vector<glm::vec3> sb = cm_lane(B, 1.9f, false, highway::cross_fall(1.9f)), nb = cm_lane(B, 1.9f, true, highway::cross_fall(1.9f));
    add("south-sb", sb, 24.0f, false, false);
    add("south-nb", nb, 24.0f, false, false);
    // the ramps, each in the order it is driven (R4 and R3 have their points the other way: highway.h ramp_line)
    const char* rname[4] = { "R1", "R2", "R4", "R3" };
    for (int r = 0; r < 4; ++r) {
        const int li = highway::ramp_line(r);
        if (li < 0) continue;
        std::vector<glm::vec3> p = highway::line_points(li);
        if (r >= 2) std::reverse(p.begin(), p.end());
        add(rname[r], p, 15.0f, true, true);
    }
    // the side road to the tower and its T junction with the south highway: in on a right turn, out on a left
    // turn across the southbound lane (it gives way)
    const std::vector<glm::vec3> T = highway::tower_road_to_gate();      // (to the gate: the line itself runs on under it to the slab)
    const std::vector<glm::vec3> tin = cm_lane(T, 1.5f, false, 0.03f), tout = cm_lane(T, 1.5f, true, 0.03f);
    const int l_tin = add("tower-in", tin, 11.0f, false, false), l_tout = add("tower-out", tout, 11.0f, false, false);
    (void)l_tin; (void)l_tout;
    {
        const glm::vec2 j(T.front().x, T.front().z);
        const float us = cm_u_near(sb, j), un = cm_u_near(nb, j);
        float tl = 0.0f; for (size_t i = 1; i < tout.size(); ++i) tl += glm::distance(tout[i], tout[i - 1]);
        std::vector<glm::vec3> t_in = cm_corner(sb, tin, true, 7.0f, 7.0f), t_out = cm_corner(tout, nb, false, 12.0f, 12.0f);
        if (t_in.empty()) t_in = cm_join(sb, std::max(us - 16.0f, 0.0f), tin, 9.0f);
        if (t_out.empty()) t_out = cm_join(tout, std::max(tl - 5.0f, 0.0f), nb, un + 16.0f);
        add("turn-in", std::move(t_in), 7.0f, false, true);
        // (2026-12-02: traffic lights stand here - signals.cpp - and decide who goes: the way out gives way to
        //  nobody. Without the lights, VIBE_NO_SIGNALS, it gives way as before.)
        add("turn-out", std::move(t_out), 7.0f, std::getenv("VIBE_NO_SIGNALS") != nullptr, true);
    }
    // THE CAR PARK (make_tower.py: Blender X east, Y north, from the plot's middle; game x = kTowerX + X, z = kTowerZ - Y)
    {
        const float yv = kTowerH + 0.06f;
        auto G = [&](float X, float Y) { return glm::vec3(kTowerX + X, yv, kTowerZ - Y); };
        auto G2 = [&](float X, float Y) { return glm::vec2(kTowerX + X, kTowerZ - Y); };
        const glm::vec2 kE(1.0f, 0.0f), kW(-1.0f, 0.0f), kN(0.0f, -1.0f), kS(0.0f, 1.0f);
        float AX[5]; for (int k = 0; k < 5; ++k) AX[k] = 13.5f + 15.5f * float(k) + 7.75f;
        // in at the gate (the lane's end), north up the east aisle, west along the north end
        std::vector<glm::vec3> pin; pin.push_back(tin.back());
        pin.push_back(G(106.0f, 1.5f));
        cm_curve(pin, G2(100.0f, 8.0f), kN, yv);
        pin.push_back(G(100.0f, 58.0f));
        cm_curve(pin, G2(93.0f, 67.0f), kW, yv);
        for (float X = 90.0f; X > AX[0] + 7.0f; X -= 3.0f) pin.push_back(G(X, 67.0f));
        pin.push_back(G(AX[0] + 7.0f, 67.0f));
        add("park-in", pin, 4.5f, false, true);
        // down each aisle (it gives way where it runs into the way out)
        const int aisle0 = int(S.lanes.size());
        static const char* an[5] = { "aisle-1", "aisle-2", "aisle-3", "aisle-4", "aisle-5" };
        for (int k = 0; k < 5; ++k) {
            std::vector<glm::vec3> a; a.push_back(G(AX[k] + 6.0f, 67.0f)); a.push_back(G(AX[k] + 5.0f, 67.0f));
            cm_curve(a, G2(AX[k], 60.0f), kS, yv);
            for (float Y = 57.0f; Y > -60.0f; Y -= 3.0f) a.push_back(G(AX[k], Y));
            a.push_back(G(AX[k], -60.0f));
            cm_curve(a, G2(AX[k] + 6.0f, -67.0f), kE, yv);
            add(an[k], a, 4.0f, true, true);
        }
        // out: east along the south end, north up the east aisle, out at the gate (on to the lane out)
        // (it BEGINS where aisle-1 ends, AX[0] + 6 - it began a metre behind that: a car's place along its route can
        //  only go forward, so at that step back every car out of aisle-1 lost its route, stood, and the car park
        //  filled up behind it - 2026-12-01, the owner's "huge traffic jams")
        std::vector<glm::vec3> pout; pout.push_back(G(AX[0] + 6.0f, -67.0f)); pout.push_back(G(AX[0] + 8.0f, -67.0f));
        for (float X = AX[0] + 11.0f; X < 93.0f; X += 3.0f) pout.push_back(G(X, -67.0f));
        pout.push_back(G(93.0f, -67.0f));
        cm_curve(pout, G2(100.0f, -58.0f), kN, yv);
        pout.push_back(G(100.0f, -8.0f));
        cm_curve(pout, G2(106.0f, -1.5f), kE, yv);
        pout.push_back(tout.front());
        add("park-out", pout, 4.5f, false, true);
        // the bays either side of each aisle, not by the walkway (|Y| < 4.5) nor where the aisles turn
        for (int k = 0; k < 5; ++k) {
            const float xr = 13.5f + 15.5f * float(k);
            for (int j = 0; j <= 50; ++j) {
                const float Y = -62.75f + 2.5f * float(j);
                if (std::abs(Y) < 4.5f || std::abs(Y) > 56.0f) continue;
                S.bays.push_back({ G(xr + 2.5f, Y), -1.5707963f, aisle0 + k });            // (row k's east side: nose west)
                S.bays.push_back({ G(xr + 15.5f - 2.5f, Y), 1.5707963f, aisle0 + k });     // (row k + 1's west side: nose east)
            }
        }
        // the walk: along the walkway (Y 0) to the lobby's door (X -29) and in
        for (float X = 100.0f; X > -29.0f; X -= 4.0f) S.walk.push_back(G(X, 0.0f) + glm::vec3(0.0f, X < 4.0f ? 0.14f : 0.0f, 0.0f));
        S.walk.push_back(G(-29.0f, 0.0f) + glm::vec3(0.0f, 0.16f, 0.0f));
        S.walk.push_back(G(-37.0f, 0.0f) + glm::vec3(0.0f, 0.16f, 0.0f));
    }
    // THE AIRFIELD: its road from the base (x 1312) to the coast road (x 1534 at z -430), a lane each way, and
    // the mouth: out on a right turn (south), in on a left turn across the southbound lane (it gives way)
    {
        const std::vector<glm::vec3>& C = highway::line_points(0);
        int ci = 0; float cd = 1e30f;
        for (size_t i = 0; i < C.size(); ++i) { const float d = glm::distance(glm::vec2(C[i].x, C[i].z), glm::vec2(1534.0f, -430.0f)); if (d < cd) { cd = d; ci = int(i); } }
        if (cd < 40.0f && C.size() > 20) {
            // the course's two lanes here, 120 m either way of the mouth, in the order they are driven
            std::vector<glm::vec3> piece;
            for (int k = -30; k <= 30; ++k) piece.push_back(C[size_t((ci + k + int(C.size())) % int(C.size()))]);
            const bool line_south = piece.back().z > piece.front().z;
            const std::vector<glm::vec3> csb = cm_lane(piece, 1.9f, !line_south, highway::cross_fall(1.9f)), cnb = cm_lane(piece, 1.9f, line_south, highway::cross_fall(1.9f));
            auto lane_x = [&](float z, float side) {      // (the airfield's road: level with the ground)
                std::vector<glm::vec3> p;
                const float x0 = side > 0.0f ? 1322.0f : 1518.0f, x1 = side > 0.0f ? 1518.0f : 1322.0f, st = side > 0.0f ? 4.0f : -4.0f;      // (2026-12-07: the garage at x 1322, not 1312 by the taxiway - and only when the staff car park is full)
                for (float x = x0; side > 0.0f ? x <= x1 : x >= x1; x += st) p.push_back(glm::vec3(x, world_ground_height(x, z, wl, 9) + 0.04f, z));
                return p;
            };
            const std::vector<glm::vec3> eb = lane_x(-427.5f, 1.0f), wb = lane_x(-432.5f, -1.0f);
            const int l_out = add("base-out", eb, 11.0f, false, false), l_in = add("base-in", wb, 11.0f, false, false);
            float el = 0.0f; for (size_t i = 1; i < eb.size(); ++i) el += glm::distance(eb[i], eb[i - 1]);
            // (2026-12-07: traffic lights at the mouth - signals.cpp - decide who goes: the way out gives way to nobody;
            //  without them, VIBE_NO_SIGNALS, it gives way as before)
            const bool no_field = std::getenv("VIBE_NO_AIRFIELD") != nullptr;      // VIBE_NO_AIRFIELD=1: no airfield - no model, people or aircraft (the ground stays), no lights at its mouth
            const bool split = std::getenv("VIBE_AIRFIELD_LIGHTS_TOWER") == nullptr;      // (2026-12-07, the third round: split phases - signals.cpp; VIBE_AIRFIELD_LIGHTS_TOWER=1: the tower's two, the left turn in giving way to the southbound lane)
            const bool no_lights = std::getenv("VIBE_NO_SIGNALS") || std::getenv("VIBE_NO_AIRFIELD_SIGNALS") || no_field;      // VIBE_NO_AIRFIELD_SIGNALS=1: no traffic lights at the airfield's mouth (its turns give way, as before)
            add("base-mouth-out", cm_join(eb, el, csb, cm_u_near(csb, glm::vec2(1532.0f, -430.0f)) + 14.0f), 7.0f, no_lights, true);
            add("base-mouth-in", cm_join(cnb, cm_u_near(cnb, glm::vec2(1536.0f, -430.0f)) - 16.0f, wb, 0.0f), 7.0f, no_lights || !split, true);      // (the tower's phases: the left turn in goes with the oncoming traffic - it gives way)
            S.homes.push_back({ "airfield", l_out, l_in, 0.8f });
            // THE STAFF CAR PARK (2026-12-07, the owner: "on the airfield cars are driving to the airplanes. add a car park
            // where cars park and people walk to their offices or hangars"; engine/airfield.h kStaff*, the model's
            // make_airfield.py staff_car_park). Those who live at the airfield drove to the end of the road in - by the
            // taxiway, at the apron's corner - and stood there until nobody saw them. Now they turn off it into the car
            // park, park, and walk to the operations building, the tower or the hangar; their cars stand in the bays
            // while seen (npc/commute.cpp "HOME'S OWN CAR PARK"). The road's end is the garage only when no bay is free.
            // VIBE_NO_STAFF_PARK=1: as before.
            if (!std::getenv("VIBE_NO_STAFF_PARK")) {
                const float yv = airfield::kLevel + airfield::kPaveTop + 0.02f;
                auto G = [&](float X, float Y) { return glm::vec3(airfield::kOriginX + X, yv, airfield::kOriginZ - Y); };
                auto G2 = [&](float X, float Y) { return glm::vec2(airfield::kOriginX + X, airfield::kOriginZ - Y); };
                const float AY = airfield::kStaffAisleY, XI = airfield::kStaffInX, XO = airfield::kStaffOutX;
                const float sg = XO > XI ? 1.0f : -1.0f;      // (the aisle's way along X: west, from the way in at the east end)
                std::vector<glm::vec3> a;      // in at XI, north, along the aisle, south at XO
                for (float Y = -11.0f; Y < AY - 5.0f; Y += 3.0f) a.push_back(G(XI, Y));
                a.push_back(G(XI, AY - 5.0f));
                cm_curve(a, G2(XI + sg * 5.0f, AY), glm::vec2(sg, 0.0f), yv);
                for (float X = XI + sg * 8.0f; sg * (XO - 5.0f * sg - X) > 0.0f; X += sg * 3.0f) a.push_back(G(X, AY));
                a.push_back(G(XO - sg * 5.0f, AY));
                cm_curve(a, G2(XO, AY - 5.0f), glm::vec2(0.0f, 1.0f), yv);
                for (float Y = AY - 8.0f; Y > -11.0f; Y -= 3.0f) a.push_back(G(XO, Y));
                a.push_back(G(XO, -11.0f));
                const int l_aisle = add("staff-park", a, 4.0f, false, true);
                add("staff-in", cm_join(wb, cm_u_near(wb, G2(XI + 9.0f, -17.5f)), a, 0.0f), 5.0f, false, true);      // (a right turn off the lane in)
                float al = 0.0f; for (size_t i = 1; i < a.size(); ++i) al += glm::distance(a[i], a[i - 1]);
                add("staff-out", cm_join(a, al, eb, cm_u_near(eb, G2(XO + 10.0f, -22.5f))), 5.0f, true, true);       // (a left turn across it: gives way)
                // the walks: from the aisle to the operations building's lobby, to the tower's door, to the hangar
                const int w0 = int(S.walks.size());
                // (FOOTPATHS behind the north row, 1.2 m past the cars' noses - a driver walks from his door straight to the path
                //  and along it, never along the aisle: npc/commute.cpp; who parks in the south row crosses the aisle square to it)
                const float FY = AY + airfield::kStaffRow + 3.6f;
                auto path = [&](float x0, float x1) { std::vector<glm::vec3> p; const float st = x1 > x0 ? 2.0f : -2.0f; for (float X = x0; st > 0.0f ? X < x1 : X > x1; X += st) p.push_back(G(X, FY)); p.push_back(G(x1, FY)); return p; };
                std::vector<glm::vec3> w_ops = path(136.0f, airfield::kStaffWalkX), w_tower = path(170.0f, 136.0f), w_hangar = path(156.0f, 132.0f);
                for (const glm::vec3 p : { G(airfield::kStaffWalkX, 24.0f), G(190.0f, 33.0f), G(190.0f, 39.0f), G(190.0f, 44.5f) + glm::vec3(0.0f, 0.2f, 0.0f) }) w_ops.push_back(p);
                for (const glm::vec3 p : { G(125.5f, 25.5f), G(123.0f, 27.5f), G(123.0f, 29.5f) + glm::vec3(0.0f, 0.15f, 0.0f) }) w_tower.push_back(p);
                for (const glm::vec3 p : { G(118.0f, FY), G(104.0f, 22.0f), G(95.0f, 30.0f), G(95.0f, 100.0f), G(0.0f, 100.0f), G(0.0f, 119.0f), G(0.0f, 127.0f) }) w_hangar.push_back(p);
                S.walks.push_back(w_ops); S.walks.push_back(w_tower); S.walks.push_back(w_hangar);
                const int home = int(S.homes.size()) - 1;
                int nb = 0;
                for (int k = 0; k < airfield::kStaffBays; ++k) {
                    const float X = airfield::kStaffBay0 + airfield::kStaffPitch * float(k);
                    const int walk = X > 166.0f ? w0 : X > 152.0f ? w0 + 1 : w0 + 2;
                    if (std::abs(X - airfield::kStaffWalkX) >= 2.0f) { S.bays.push_back({ G(X, AY + airfield::kStaffRow), 0.0f, l_aisle, home, walk }); ++nb; }      // (nose north)
                    S.bays.push_back({ G(X, AY - airfield::kStaffRow), 3.14159265f, l_aisle, home, walk }); ++nb;                                                  // (nose south)
                }
                // THE STAFF LANE (2026-12-07, the third round of "the entrance to the airfield is causing major traffic
                // jams"; engine/airfield.h kStaffLane*, make_airfield.py staff_lane, its boom: places/gates.cpp). Those who
                // live here leave the lane in over the taper before the scanner, wait at their own booth for the badge
                // check and drive on over the forecourt straight into the aisle of their car park; for the garage (a full
                // car park) a merge back onto the lane in, past the booths. The scanner's lane stays for everybody else.
                // The lane in is driven at 8 m/s (it was 11): the base's road; and so the planner (by time) sends every
                // commuter by the staff lane - the commuters are all people who live here.
                if (!airfield_staff_lane_off()) {
                    const float zs = airfield::kStaffLaneZ;
                    auto gp = [&](float x, float z) { return glm::vec3(x, world_ground_height(x, z, wl, 9) + 0.04f, z); };
                    std::vector<glm::vec3> sl;
                    sl.push_back(gp(airfield::kStaffTaper1X + 8.0f, -432.5f));
                    sl.push_back(gp(airfield::kStaffTaper1X + 4.0f, -432.5f));
                    cm_curve(sl, glm::vec2(airfield::kStaffTaper0X, zs), glm::vec2(-1.0f, 0.0f), gp(0.5f * (airfield::kStaffTaper0X + airfield::kStaffTaper1X), zs).y);
                    for (float x = airfield::kStaffTaper0X - 4.0f; x > 1420.5f; x -= 4.0f) sl.push_back(x < 1440.0f ? glm::vec3(x, yv, zs) : gp(x, zs));
                    sl.push_back(glm::vec3(1420.0f, yv, zs));
                    cm_curve(sl, G2(XI, 0.0f), glm::vec2(0.0f, -1.0f), yv);      // (into the aisle's way in, 11 m along it)
                    sl.push_back(G(XI, 3.0f));
                    S.lanes[size_t(l_in)].v_max = 8.0f;
                    add("staff-lane", sl, 10.0f, true, true);
                    add("staff-lane-out", cm_join(sl, cm_u_near(sl, glm::vec2(1432.0f, zs)), wb, cm_u_near(wb, glm::vec2(1398.0f, -432.5f))), 8.0f, true, true);
                }
                log::infof("[commute] the airfield's staff car park: %d bays, the aisle %zu points", nb, a.size());
            }
        }
    }
    // THE SHOPPING CENTRE (2026-12-10, the owner: "the entrance to the shopping mall must be much more serious, also
    // from the other side"; the roads: assets/places/mall/mall.roads - since 2026-12-11 (agent "mall4": the centre moved
    // 50 m south and turned to face south) mall/main off the SOUTH HIGHWAY at the road works depot's crossroads, mall/west
    // off the coast road; the car park: engine/mall_park.h, whose layout lies turned half round in the plot: to_plot). A lane each way on both roads, the four turns at each mouth
    // (the left turn in gives way to the oncoming lane - the lights give it a phase of its own when it holds its lane:
    // places/signals.cpp; the ways out give way to nobody with lights), the ring road one way round, and each half
    // aisle's lane in and lane out. Which entrance a car takes is the planner's: the quicker way from where it is.
    // VIBE_NO_MALL_TRAFFIC=1: nobody drives to the shopping centre (its roads and car park as before: empty of traffic).
    if (!std::getenv("VIBE_NO_MALL_TRAFFIC") && !std::getenv("VIBE_NO_PLACE_PACKAGES") && !place_package::hook_names(std::getenv("VIBE_NO_PLACE"), "mall")) {
        const glm::vec3 O = places::home().origin("mall", glm::vec3(0.0f));
        const std::vector<glm::vec3>* Mp = highway::road_points("mall/main");
        const std::vector<glm::vec3>* Ep = highway::road_points("mall/west");
        const std::vector<place_marks::Mark> marks = place_marks_read("pkg:mall/mall.col", O);
        if (O != glm::vec3(0.0f) && Mp && Ep && Mp->size() >= 6 && Ep->size() >= 6) {
            namespace mp = mall_park;
            const float yv = O.y + mp::kTop + 0.02f;
            // (G, G2, P: a point of the layout - mall_park.h's numbers - in the world; kE .. kS: the layout's ways in the world)
            auto G = [&](float x, float z) { return glm::vec3(O.x + mp::to_plot(x), yv, O.z + mp::to_plot(z)); };
            auto G2 = [&](float x, float z) { return glm::vec2(O.x + mp::to_plot(x), O.z + mp::to_plot(z)); };
            auto xz2 = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
            const glm::vec2 kE(mp::kTurn, 0.0f), kW(-mp::kTurn, 0.0f), kN(0.0f, -mp::kTurn), kS(0.0f, mp::kTurn);
            auto plen = [](const std::vector<glm::vec3>& p) { float l = 0.0f; for (size_t i = 1; i < p.size(); ++i) l += glm::distance(p[i], p[i - 1]); return l; };
            // a road from the public road to the plot: its points in that order, cut `cut` m outside the plot's edge
            auto road_in = [&](const std::vector<glm::vec3>& R, float cut) {
                std::vector<glm::vec3> p = R;
                auto inside = [&](glm::vec3 q, float m) { return std::abs(q.x - O.x) < 78.0f + m && std::abs(q.z - O.z) < 81.0f + m; };
                if (inside(p.front(), 1.0f)) std::reverse(p.begin(), p.end());
                while (p.size() > 4 && inside(p.back(), cut)) p.pop_back();
                return p;
            };
            auto lane_off = [&](const std::vector<glm::vec3>& R, const char* name, float fallback) {      // (the lanes' distance from the middle: where the stop line is marked)
                const place_marks::Mark* m = place_marks::find(marks, "stopline", name);
                if (!m) return fallback;
                float bd = 1e9f; for (const glm::vec3& q : R) bd = std::min(bd, glm::distance(xz2(q), xz2(m->p)));
                return bd > 0.8f && bd < 4.0f ? bd : fallback;
            };
            const bool lights = !std::getenv("VIBE_NO_SIGNALS") && !std::getenv("VIBE_NO_MALL_SIGNALS");
            // the turns at a mouth: `near` is the public road's lane on the side the road leaves it, `far` the other
            auto mouth = [&](const char* nm, const std::vector<glm::vec3>& near_l, const std::vector<glm::vec3>& far_l, const std::vector<glm::vec3>& in, const std::vector<glm::vec3>& out, glm::vec2 j, bool lights) {
                const float un = cm_u_near(near_l, j), uf = cm_u_near(far_l, j), ol = plen(out);
                const std::string n(nm);
                // (the two turns in end 6 m apart on the lane in, the two out begin 6 m apart on the lane out: a lane's end joins the
                //  NEAREST lane - npc/commute.cpp find_join - and two turns ending at one point joined each other's end: nothing)
                add((n + "-right-in").c_str(), cm_join(near_l, std::max(un - 14.0f, 0.0f), in, 9.0f), 6.5f, false, true);
                add((n + "-left-in").c_str(), cm_join(far_l, std::max(uf - 15.0f, 0.0f), in, 15.0f), 6.0f, true, true);       // (across the oncoming lane: it gives way)
                add((n + "-right-out").c_str(), cm_join(out, std::max(ol - 9.0f, 0.0f), near_l, un + 14.0f), 6.5f, !lights, true);
                add((n + "-left-out").c_str(), cm_join(out, std::max(ol - 15.0f, 0.0f), far_l, uf + 15.0f), 6.0f, !lights, true);
            };
            // THE MAIN ROAD off the south highway (the layout's main gate), the WEST ROAD off the coast road (the layout's east gate)
            const std::vector<glm::vec3> M = road_in(*Mp, 2.0f), E = road_in(*Ep, 2.0f);
            const float om = lane_off(M, "main", 2.7f), oe = lane_off(E, "west", 1.75f);
            const std::vector<glm::vec3> m_in = cm_lane(M, om, false, 0.03f), m_out = cm_lane(M, om, true, 0.03f);
            const std::vector<glm::vec3> e_in = cm_lane(E, oe, false, 0.03f), e_out = cm_lane(E, oe, true, 0.03f);
            add("mall-main-in", m_in, 9.0f, false, false); add("mall-main-out", m_out, 9.0f, false, false);
            add("mall-west-in", e_in, 8.0f, false, false); add("mall-west-out", e_out, 8.0f, false, false);
            {
                const std::vector<glm::vec3>& C = highway::line_points(0);
                int ci = 0; float cd = 1e30f;
                for (size_t i = 0; i < C.size(); ++i) { const float d = glm::distance(xz2(C[i]), xz2(E.front())); if (d < cd) { cd = d; ci = int(i); } }
                if (cd < 40.0f && C.size() > 80) {
                    std::vector<glm::vec3> piece;
                    for (int k = -30; k <= 30; ++k) piece.push_back(C[size_t((ci + k + int(C.size())) % int(C.size()))]);
                    const std::vector<glm::vec3> a = cm_lane(piece, 1.9f, false, highway::cross_fall(1.9f)), b = cm_lane(piece, 1.9f, true, highway::cross_fall(1.9f));
                    const glm::vec2 q = xz2(E[std::min<size_t>(3, E.size() - 1)]);
                    auto dmin = [&](const std::vector<glm::vec3>& L) { float d = 1e9f; for (const glm::vec3& p : L) d = std::min(d, glm::distance(xz2(p), q)); return d; };
                    const bool a_near = dmin(a) < dmin(b);
                    mouth("mall-west", a_near ? a : b, a_near ? b : a, e_in, e_out, xz2(E.front()), lights);
                }
                const glm::vec2 q = xz2(M[std::min<size_t>(3, M.size() - 1)]);
                auto dmin = [&](const std::vector<glm::vec3>& L) { float d = 1e9f; for (const glm::vec3& p : L) d = std::min(d, glm::distance(xz2(p), q)); return d; };
                const bool sb_near = dmin(sb) < dmin(nb);
                mouth("mall-main", sb_near ? sb : nb, sb_near ? nb : sb, m_in, m_out, xz2(M.front()), lights);
                // SHORESIDE, A THIRD HOME (the owner: "also from the other side (direction residential town)"): some of the
                // commuters live in the quarter 900 m down the south highway. They leave by its road (a lane each way, the turns
                // at its mouth give way - no lights there) for the tower, or north for the shopping centre, which they enter by
                // its main road at the crossroads (a left turn across the southbound lane - its protected turn: signals.cpp). Home is the road's end at the quarter's gate. VIBE_NO_SHORE_COMMUTE=1: nobody lives there.
                if (with_shore && !std::getenv("VIBE_NO_SHORE_COMMUTE") && !std::getenv("VIBE_NO_SHORESIDE") && highway::shoreside_road_line() >= 0) {
                    const std::vector<glm::vec3>& SR = highway::line_points(highway::shoreside_road_line());      // (from the highway to the gate)
                    if (SR.size() >= 12) {
                        const std::vector<glm::vec3> s_in = cm_lane(SR, 1.5f, false, 0.03f), s_out = cm_lane(SR, 1.5f, true, 0.03f);
                        const int l_in = add("shore-in", s_in, 9.0f, false, false), l_out = add("shore-out", s_out, 9.0f, false, false);
                        const glm::vec2 sq = xz2(SR[3]);
                        auto sdmin = [&](const std::vector<glm::vec3>& L) { float d = 1e9f; for (const glm::vec3& p : L) d = std::min(d, glm::distance(xz2(p), sq)); return d; };
                        const bool s_near = sdmin(sb) < sdmin(nb);
                        mouth("shore", s_near ? sb : nb, s_near ? nb : sb, s_in, s_out, xz2(SR.front()), false);
                        S.homes.push_back({ "shoreside", l_out, l_in, 0.3f });
                    }
                }
            }
            // THE RING ROAD, one way: west along the north leg, south down the west leg, east before the front, north up the east leg
            const float RN = mp::kRingN, RX = mp::kRingX, FZ = mp::kFrontZ;
            std::vector<glm::vec3> rw, re;
            for (float x = 68.0f; x > -70.0f; x -= 4.0f) rw.push_back(G(x, RN));
            rw.push_back(G(-70.0f, RN));
            cm_curve(rw, G2(-RX, RN + 4.75f), kS, yv);
            for (float z = RN + 8.0f; z < -16.6f; z += 4.0f) rw.push_back(G(-RX, z));
            rw.push_back(G(-RX, -16.5f));
            cm_curve(rw, G2(-69.0f, FZ), kE, yv);
            for (float x = -65.0f; x < 0.0f; x += 4.0f) rw.push_back(G(x, FZ));
            rw.push_back(G(0.0f, FZ));
            re.push_back(G(0.0f, FZ));
            for (float x = 4.0f; x < 69.0f; x += 4.0f) re.push_back(G(x, FZ));
            re.push_back(G(69.0f, FZ));
            cm_curve(re, G2(RX, -16.5f), kN, yv);
            for (float z = -20.0f; z > RN + 4.75f; z -= 4.0f) re.push_back(G(RX, z));
            re.push_back(G(RX, RN + 4.75f));
            cm_curve(re, G2(68.0f, RN), kW, yv);
            const int l_rw = add("mall-ring-west", rw, 5.0f, false, true), l_re = add("mall-ring-east", re, 5.0f, false, true);
            (void)l_rw; (void)l_re;
            // the gates: in from each road onto the ring (giving way to who is on it), out from the ring onto each road
            {
                std::vector<glm::vec3> gi{ m_in[m_in.size() - 2], m_in.back() };
                cm_curve(gi, G2(-69.5f, RN), kW, yv);
                add("mall-gate-main-in", gi, 4.0f, true, true);
                std::vector<glm::vec3> go{ G(-44.0f, RN), G(-47.0f, RN) };
                cm_curve(go, xz2(m_out.front()), glm::normalize(xz2(m_out[1]) - xz2(m_out[0])), yv);
                add("mall-gate-main-out", go, 4.0f, false, true);
                std::vector<glm::vec3> ei{ e_in[e_in.size() - 2], e_in.back() };
                // (2026-12-11, agent "mall5": the gate lies beyond the front road - mall_park.h kWestGateZ. The way in turns onto
                //  the leg BEFORE aisle e3's way in, runs down it beside the ring's own line and merges with the ring past e3's
                //  mouth; `mall-gate-west-e3` is its own turn into aisle e3 - the ring's turn into it begins where the ring's
                //  corner ends, so the two cannot share it. With it all three aisles of this half lie ahead of the gate.)
                cm_curve(ei, G2(mp::kWestInX, mp::kWestInJoinZ), kN, yv);
                for (float z = mp::kWestInJoinZ - 2.0f; z > -19.9f; z -= 2.0f) ei.push_back(G(mp::kWestInX, z));
                ei.push_back(G(mp::kWestInX, -20.0f));
                cm_curve(ei, G2(RX, -27.0f), kN, yv);      // (it ends ON the ring's line: a lane's end off another lane is blended onto it from its middle on)
                add("mall-gate-west-in", ei, 4.0f, true, true);
                const float z3 = mp::kAisleZ[2] + mp::kLaneOff;
                std::vector<glm::vec3> e3{ G(mp::kWestInX, mp::kWestInJoinZ - 2.5f), G(mp::kWestInX, mp::kWestInJoinZ - 4.5f) };
                cm_curve(e3, G2(70.3f, z3), kW, yv);
                e3.push_back(G(67.5f, z3)); e3.push_back(G(64.5f, z3));
                add("mall-gate-west-e3", e3, 3.5f, true, true);
                // (off the front road round the plaza's end, up the leg's inner side and out: the gate lies beyond the front road)
                std::vector<glm::vec3> eo{ G(57.0f, FZ), G(60.0f, FZ), G(66.0f, FZ) };
                cm_curve(eo, G2(mp::kWestOutX, FZ + 5.6f), kS, yv);
                eo.push_back(G(mp::kWestOutX, mp::kWestGateZ + 1.75f - 6.4f));
                cm_curve(eo, xz2(e_out.front()), glm::normalize(xz2(e_out[1]) - xz2(e_out[0])), yv);
                add("mall-gate-west-out", eo, 4.5f, false, true);
            }
            // the half aisles: a lane in and a lane out each, through the outer end's opening between two blocks' kerbed caps (the third
            // round; until then over an island across the aisle). The curves keep 1.85 m between a car's middle and the caps' kerbs.
            int a_in[2][3], a_out[2][3];
            for (int h = 0; h < 2; ++h) for (int k = 0; k < 3; ++k) {
                const float zk = mp::kAisleZ[k], sx = h == 0 ? -1.0f : 1.0f, lo = mp::kLaneOff;
                // (west half: in along its north side from the leg driven south; east half: in along its south side from the leg driven north)
                const float zi = zk + (h == 0 ? -lo : lo), zo = zk + (h == 0 ? lo : -lo), zs = h == 0 ? -8.0f : 8.0f;
                std::vector<glm::vec3> in{ G(sx * RX, zk + zs - (h == 0 ? 2.0f : -2.0f)), G(sx * RX, zk + zs) };
                // (the turn is over before the first bay, x 69.5: a curve that ran on to 67.5 swept the outermost bay - a parked car there held every car that came)
                cm_curve(in, G2(sx * 70.3f, zi), glm::vec2(-sx, 0.0f), yv);
                for (float x = 67.5f; x > 6.0f; x -= 3.0f) in.push_back(G(sx * x, zi));
                in.push_back(G(sx * 5.8f, zi));
                std::vector<glm::vec3> out;
                for (float x = 6.5f; x < 70.0f; x += 3.0f) out.push_back(G(sx * x, zo));
                out.push_back(G(sx * 70.3f, zo));
                cm_curve(out, G2(sx * RX, zk - zs), h == 0 ? kS : kN, yv);
                static const char* nin[2][3] = { { "mall-aisle-w1-in", "mall-aisle-w2-in", "mall-aisle-w3-in" }, { "mall-aisle-e1-in", "mall-aisle-e2-in", "mall-aisle-e3-in" } };
                static const char* nout[2][3] = { { "mall-aisle-w1-out", "mall-aisle-w2-out", "mall-aisle-w3-out" }, { "mall-aisle-e1-out", "mall-aisle-e2-out", "mall-aisle-e3-out" } };
                a_in[h][k] = add(nin[h][k], in, 3.5f, false, true);
                a_out[h][k] = add(nout[h][k], out, 3.5f, true, true);
            }
            // the walks to the doors: the west half's along the marked walkway (its zebras over every aisle and the road
            // before the front), the east half's down the middle lane to the crossing before the doors
            const int w_west = int(S.walks.size());
            {
                auto P = [&](float x, float z) { return glm::vec3(O.x + mp::to_plot(x), O.y + (z > -7.0f ? mp::kPlaza : mp::kTop) + 0.02f, O.z + mp::to_plot(z)); };
                std::vector<glm::vec3> ww, we;
                for (float z = -72.0f; z < -4.5f; z += 2.0f) ww.push_back(P(mp::kWalkX, z));
                for (float x = mp::kWalkX + 2.0f; x < -4.0f; x += 4.0f) ww.push_back(P(x, -3.5f));
                for (float z = -72.0f; z < -15.0f; z += 2.0f) we.push_back(P(2.0f, z));
                we.push_back(P(0.6f, -13.0f)); we.push_back(P(0.0f, -10.5f)); we.push_back(P(0.0f, -7.0f));
                for (std::vector<glm::vec3>* w : { &ww, &we }) { w->push_back(P(0.0f, -1.0f)); w->push_back(P(0.0f, 4.0f)); w->push_back(P(0.0f, 9.5f)); }
                S.walks.push_back(ww); S.walks.push_back(we);
            }
            int nbay = 0;
            if (const std::string col = res::resolve("pkg:mall/mall.col"); !col.empty())
                if (FILE* f = std::fopen(col.c_str(), "r")) {
                    char line[256];
                    while (std::fgets(line, sizeof(line), f)) {
                        glm::vec3 p; float yaw = 0.0f;
                        if (std::sscanf(line, "bay %f %f %f %f", &p.x, &p.y, &p.z, &yaw) != 4) continue;
                        p.x = mp::from_plot(p.x); p.z = mp::from_plot(p.z);      // (the file's plot frame -> the layout's)
                        const int k = mp::bay_aisle(p.z);
                        if (k < 0 || !mp::bay_commuter(p.x, p.z)) continue;
                        const int h = p.x < 0.0f ? 0 : 1;
                        npc::CommuteSetup::Bay B;
                        // (the file's yaw looks at the aisle: nose first is the other way. Where the car stands: the bay's middle
                        //  across, and along it mall_park::kCarFromAisle from the aisle's middle - squarely in the bay, its nose clear
                        //  of the island's kerb, whatever the file's point; 2026-12-10, a visitor stood across a bay line)
                        const float za = mp::kAisleZ[k] + (p.z > mp::kAisleZ[k] ? 1.0f : -1.0f) * mp::kCarFromAisle;
                        B.p = G(p.x, za); B.yaw = yaw + 3.14159265f;
                        B.aisle = a_in[h][k]; B.aisle_out = a_out[h][k]; B.walk = w_west + h; B.work = 1; B.via_aisle = true;
                        S.bays.push_back(B); ++nbay;
                    }
                    std::fclose(f);
                }
            S.work_share = { 0.74f, 0.26f };
            log::infof("[commute] the shopping centre: main road %zu points (lanes %.2f m off its middle), west road %zu points (%.2f m), %d bays for visitors", M.size(), double(om), E.size(), double(oe), nbay);
        }
    }
    // THE SERVICE STATION: in by its way into the parking aisle (the site's paths "inpark" and "aisle"), out by
    // "outpark" (npc.cpp World::set_commute reads them from the site)
    if (with_station) {
        const int l_in = add("site:inpark+aisle", {}, 4.2f, false, true);
        const int l_out = add("site:outpark", {}, 4.2f, true, true);
        add("site-turn:inpark", {}, 6.0f, true, true);         // (in from the far lane: a left turn across the near one)
        S.homes.push_back({ "station", l_out, l_in, 0.2f });
    }
    return S;
}
// VIBE_COMMUTERS=<n> (220; 0: none), VIBE_NO_COMMUTE=1: none. Without the station's ways (a site file that has
// them not) the airfield alone.
void npc_commute_set(npc::World& w, float wl) {
    if (std::getenv("VIBE_NO_COMMUTE")) return;
    const int n = std::getenv("VIBE_COMMUTERS") ? std::atoi(std::getenv("VIBE_COMMUTERS")) : 250;      // (250 since 2026-12-10: a quarter of them drive to the shopping centre; 220 before)
    if (n <= 0) return;
    const auto t0 = std::chrono::steady_clock::now();
    bool ok = w.set_commute(commute_setup(wl, true, true), n);
    std::string lg = w.commute_log();
    if (!ok) { ok = w.set_commute(commute_setup(wl, true, false), n); lg += "[commute] (without Shoreside as a home)\n" + w.commute_log(); }
    if (!ok) { ok = w.set_commute(commute_setup(wl, false, false), n); lg += "[commute] (without the station)\n" + w.commute_log(); }
    std::istringstream ls(lg);
    for (std::string line; std::getline(ls, line);) log::infof("%s", line.c_str());
    log::infof("[commute] %s: %d commuters, the graph made in %.1f ms", ok ? "on" : "NOT USABLE", ok ? n : 0,
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

// THE BEACH GUESTS' CARS (npc/beach_cars.h the geometry, npc/npc_beach.cpp the driving; 2026-12-06): the way from the
// south highway down Shoreside's road (highway.cpp: its line, a lane 1.5 m right of its middle), along the quarter's
// north street and left into the car park's aisle - and the way out again - and the car park's bays
// (assets/places/shoreside/street.col `bay`; residential.cpp place_bay_reserved leaves those a car can use free of the quarter's own cars).
void npc_beach_cars_set(npc::World& w) {
    // VIBE_NO_BEACH_CARS=1: no cars for the beach's guests - everybody comes and goes on foot along the quarter's street
    if (std::getenv("VIBE_NO_BEACH") || std::getenv("VIBE_NO_BEACH_CARS") || std::getenv("VIBE_NO_SHORESIDE")) return;
    const int li = highway::shoreside_road_line();
    if (li < 0 || highway::line_points(li).size() < 4) return;
    const std::vector<glm::vec3>& B = highway::line_points(li);        // (from the highway to the quarter's gate)
    const glm::vec3 o = places::home().origin("shoreside", glm::vec3(resi::kOriginX, resi::kOriginY, resi::kOriginZ));
    const float y = o.y + resi::kStreetTop, zs = o.z + resi::kNorthStreetZ, ax = o.x + resi::kParkMouthX, zm = o.z + resi::kParkMouthZ;
    const float lane = 1.5f, R = 4.5f, gx = B.back().x;
    npc::BeachCarSetup S;
    S.mouth = glm::vec3(ax, y, zm); S.into = glm::vec2(0.0f, -1.0f); S.length = resi::kParkLength;
    auto trim = [](std::vector<glm::vec3>& p, float m) {          // (the first metres off: clear of the highway's asphalt)
        float d = 0.0f; size_t k = 0;
        while (k + 2 < p.size() && d < m) { d += glm::distance(p[k], p[k + 1]); ++k; }
        p.erase(p.begin(), p.begin() + long(k));
    };
    // in: the road's lane down to the gate, the street's south lane east, a quarter circle left into the aisle
    S.way_in = cm_lane(B, lane, false, 0.0f);
    trim(S.way_in, 14.0f);
    for (float x = gx + 6.0f; x < ax - R - 3.0f; x += 8.0f) S.way_in.push_back(glm::vec3(x, y, zs + lane));
    S.way_in.push_back(glm::vec3(ax - R - 3.0f, y, zs + lane));
    for (float a = 0.0f; a <= 90.1f; a += 15.0f) {              // (the circle's middle (ax - R, zs + lane - R): it ends at the mouth, heading in)
        const float r = glm::radians(a);
        S.way_in.push_back(glm::vec3(ax - R + R * std::sin(r), y, zs + lane - R + R * std::cos(r)));
    }
    // out: from the aisle south, a quarter circle right on to the street's north lane, west to the gate, up the road
    for (float a = 0.0f; a <= 90.1f; a += 15.0f) {
        const float r = glm::radians(a);
        S.way_out.push_back(glm::vec3(ax - R * (1.0f - std::cos(r)), y, (zs - lane - R) + R * std::sin(r)));
    }
    for (float x = ax - R - 8.0f; x > gx + 4.0f; x -= 8.0f) S.way_out.push_back(glm::vec3(x, y, zs - lane));
    {
        std::vector<glm::vec3> up = cm_lane(B, lane, true, 0.0f);
        std::reverse(up.begin(), up.end()); trim(up, 14.0f); std::reverse(up.begin(), up.end());
        S.way_out.insert(S.way_out.end(), up.begin(), up.end());
    }
    // who comes on foot: along the road's right edge from the gate, 120 m up it - there they appear and go
    {
        const std::vector<glm::vec3> edge = cm_lane(B, 2.75f, true, 0.0f);
        float d = 0.0f;
        for (size_t i = 0; i < edge.size() && d < 120.0f; ++i) { if (i > 0) d += glm::distance(edge[i - 1], edge[i]); S.walk.push_back(edge[i]); }
    }
    if (FILE* f = std::fopen("assets/places/shoreside/street.col", "r")) {      // (the package's sidecar: bay x y z yaw toward)
        char line[256];
        while (std::fgets(line, sizeof(line), f)) {
            glm::vec3 p; float yaw = 0.0f;
            if (std::sscanf(line, "bay %f %f %f %f", &p.x, &p.y, &p.z, &yaw) != 4) continue;
            S.bays.push_back(glm::vec4(o + p, yaw));
        }
        std::fclose(f);
    }
    int good = 0;
    for (const glm::vec4& b : S.bays) if (npc::beachcars::usable({ S.mouth, S.into, S.length }, glm::vec3(b))) ++good;
    log::infof("[beach] the guests' cars: way in %zu points from (%.0f, %.1f, %.0f), way out %zu points to (%.0f, %.1f, %.0f), %zu bays of the car park, %d a car can use", S.way_in.size(),
               S.way_in.front().x, S.way_in.front().y, S.way_in.front().z, S.way_out.size(), S.way_out.back().x, S.way_out.back().y, S.way_out.back().z, S.bays.size(), good);
    w.set_beach_cars(S);
}
}

// WHAT THEY CARRY (npc.h Item; docs/ARCHITECTURE.md "What people carry"). The NPC engine says what
// somebody has in the hands and what it has set down where it is, and when it sets a thing down
// or takes it up (acts PutDown / PickUp, at View::aim). Here: the things themselves - small meshes
// put together from the box and the cylinder - and how each is held. A HOLD is the item's frame in
// the body's model space (from the chest, last frame's) and, for each hand that holds it, the
// grip: the middle of the palm, the way the fingers point, the way the palm faces - which the
// animator's hold layer (anim/hold_layer.cpp) takes the arm to, last of everything. So the arm
// swing of a walk, a clip's arms, the seat pose keep the hand that is free; the other is on the
// cup, the box, the bag. What the hand does WITH it is moved here: the cup to the mouth now and
// then, the board and the tablet up to be read (and the head looks at them), the box down on
// the table and up again.
namespace carry {

struct Piece { int mesh; glm::vec3 at, size, color; float glow; };      // mesh: 0 the box, 1 the cylinder (size: radius, half height, radius)
struct Thing { const Piece* p; int n; };
constexpr Piece kBox[] = { { 0, { 0.0f, 0.0f, 0.0f }, { 0.40f, 0.28f, 0.30f }, { 0.36f, 0.24f, 0.12f }, 0.0f },
                           { 0, { 0.0f, 0.141f, 0.0f }, { 0.06f, 0.004f, 0.302f }, { 0.55f, 0.48f, 0.34f }, 0.0f } };
constexpr Piece kClipboard[] = { { 0, { 0.0f, 0.0f, 0.0f }, { 0.23f, 0.32f, 0.006f }, { 0.30f, 0.20f, 0.11f }, 0.0f },
                                 { 0, { 0.0f, -0.012f, 0.004f }, { 0.21f, 0.27f, 0.002f }, { 0.80f, 0.80f, 0.78f }, 0.0f },
                                 { 0, { 0.0f, 0.14f, 0.007f }, { 0.09f, 0.03f, 0.008f }, { 0.55f, 0.56f, 0.58f }, 0.0f } };
constexpr Piece kCup[] = { { 1, { 0.0f, 0.0f, 0.0f }, { 0.040f, 0.055f, 0.040f }, { 0.75f, 0.72f, 0.66f }, 0.0f },
                           { 1, { 0.0f, -0.005f, 0.0f }, { 0.042f, 0.022f, 0.042f }, { 0.30f, 0.17f, 0.08f }, 0.0f },
                           { 1, { 0.0f, 0.058f, 0.0f }, { 0.043f, 0.005f, 0.043f }, { 0.05f, 0.05f, 0.05f }, 0.0f } };
constexpr Piece kBag[] = { { 0, { 0.0f, 0.0f, 0.0f }, { 0.30f, 0.34f, 0.13f }, { 0.48f, 0.36f, 0.22f }, 0.0f },
                           { 0, { -0.06f, 0.21f, 0.0f }, { 0.012f, 0.10f, 0.012f }, { 0.40f, 0.30f, 0.18f }, 0.0f },
                           { 0, { 0.06f, 0.21f, 0.0f }, { 0.012f, 0.10f, 0.012f }, { 0.40f, 0.30f, 0.18f }, 0.0f },
                           { 0, { 0.0f, 0.255f, 0.0f }, { 0.13f, 0.012f, 0.012f }, { 0.40f, 0.30f, 0.18f }, 0.0f } };
constexpr Piece kToolbox[] = { { 0, { 0.0f, 0.0f, 0.0f }, { 0.20f, 0.20f, 0.46f }, { 0.55f, 0.05f, 0.03f }, 0.0f },
                               { 0, { 0.0f, 0.103f, 0.0f }, { 0.205f, 0.01f, 0.465f }, { 0.08f, 0.08f, 0.08f }, 0.0f },
                               { 0, { 0.0f, 0.17f, -0.10f }, { 0.02f, 0.13f, 0.02f }, { 0.06f, 0.06f, 0.06f }, 0.0f },
                               { 0, { 0.0f, 0.17f, 0.10f }, { 0.02f, 0.13f, 0.02f }, { 0.06f, 0.06f, 0.06f }, 0.0f },
                               { 0, { 0.0f, 0.23f, 0.0f }, { 0.03f, 0.025f, 0.22f }, { 0.06f, 0.06f, 0.06f }, 0.0f } };
constexpr Piece kPhone[] = { { 0, { 0.0f, 0.0f, 0.0f }, { 0.074f, 0.154f, 0.009f }, { 0.02f, 0.02f, 0.022f }, 0.0f },
                             { 0, { 0.0f, 0.0f, 0.0047f }, { 0.068f, 0.146f, 0.001f }, { 0.10f, 0.14f, 0.20f }, 0.35f } };
constexpr Piece kTablet[] = { { 0, { 0.0f, 0.0f, 0.0f }, { 0.25f, 0.175f, 0.008f }, { 0.12f, 0.12f, 0.13f }, 0.0f },
                              { 0, { 0.0f, 0.0f, 0.0042f }, { 0.23f, 0.155f, 0.001f }, { 0.12f, 0.17f, 0.24f }, 0.30f } };
// (2026-12-07, the spotters' viewpoint: binoculars - two barrels along the frame's +y, which the hold turns forward - and a camera
//  with its lens the same way)
constexpr Piece kBinoculars[] = { { 1, { -0.034f, 0.0f, 0.0f }, { 0.024f, 0.065f, 0.024f }, { 0.05f, 0.05f, 0.055f }, 0.0f },
                                  { 1, { 0.034f, 0.0f, 0.0f }, { 0.024f, 0.065f, 0.024f }, { 0.05f, 0.05f, 0.055f }, 0.0f },
                                  { 0, { 0.0f, -0.015f, 0.0f }, { 0.05f, 0.05f, 0.022f }, { 0.08f, 0.085f, 0.09f }, 0.0f },
                                  { 1, { -0.034f, 0.068f, 0.0f }, { 0.026f, 0.006f, 0.026f }, { 0.02f, 0.03f, 0.05f }, 0.15f },
                                  { 1, { 0.034f, 0.068f, 0.0f }, { 0.026f, 0.006f, 0.026f }, { 0.02f, 0.03f, 0.05f }, 0.15f } };
constexpr Piece kCamera[] = { { 0, { 0.0f, 0.0f, 0.0f }, { 0.14f, 0.075f, 0.10f }, { 0.03f, 0.03f, 0.032f }, 0.0f },
                              { 0, { 0.035f, 0.0f, 0.062f }, { 0.05f, 0.05f, 0.025f }, { 0.04f, 0.04f, 0.042f }, 0.0f },
                              { 1, { 0.0f, 0.10f, 0.0f }, { 0.036f, 0.065f, 0.036f }, { 0.06f, 0.06f, 0.065f }, 0.0f },
                              { 1, { 0.0f, 0.168f, 0.0f }, { 0.038f, 0.004f, 0.038f }, { 0.02f, 0.03f, 0.06f }, 0.2f } };
inline Thing thing(uint8_t item) {
    switch (npc::Item(item)) {
    case npc::Item::Box: return { kBox, 2 };
    case npc::Item::Clipboard: return { kClipboard, 3 };
    case npc::Item::Cup: return { kCup, 3 };
    case npc::Item::Bag: return { kBag, 4 };
    case npc::Item::Toolbox: return { kToolbox, 5 };
    case npc::Item::Phone: return { kPhone, 2 };
    case npc::Item::Tablet: return { kTablet, 2 };
    case npc::Item::Binoculars: return { kBinoculars, 5 };
    case npc::Item::Camera: return { kCamera, 4 };
    default: return { nullptr, 0 };
    }
}
// How far its bottom is below its middle (what it stands on, set down).
inline float half_height(uint8_t item) {
    switch (npc::Item(item)) {
    case npc::Item::Box: return 0.14f; case npc::Item::Cup: return 0.055f; case npc::Item::Bag: return 0.17f;
    case npc::Item::Toolbox: return 0.10f; default: return 0.004f;      // (a board, a tablet, a phone lie flat)
    }
}

struct Hold {
    glm::mat4 M{1.0f};          // the item, model space
    uint8_t   hands = 0;        // 1 left, 2 right
    glm::vec3 grip[2]{}, fingers[2]{}, palm[2]{};
    float     curl[2]{ 1.0f, 1.0f };
    bool      read = false;     // the head looks at it
};

inline glm::mat4 frame(glm::vec3 p, float pitch) {
    return glm::translate(glm::mat4(1.0f), p) * glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1.0f, 0.0f, 0.0f));
}
inline void grip(Hold& h, int side, glm::vec3 at, glm::vec3 fingers, glm::vec3 palm, float curl) {
    h.hands |= uint8_t(1u << side);
    h.grip[side] = glm::vec3(h.M * glm::vec4(at, 1.0f));
    h.fingers[side] = glm::normalize(glm::mat3(h.M) * fingers);
    h.palm[side] = glm::normalize(glm::mat3(h.M) * palm);
    h.curl[side] = curl;
}

// How `item` is carried by somebody whose chest (Spine2) is at C in model space (+x right, +y up,
// -z forward). drink: 0 .. 1, how far a cup is on its way to the mouth; look: 0 .. 1, how far a
// board, a tablet or a phone is up to be read.
inline Hold carried(uint8_t item, glm::vec3 C, float drink, float look) {
    Hold h;
    switch (npc::Item(item)) {
    case npc::Item::Box:
        h.M = frame(C + glm::vec3(0.0f, -0.36f, -0.31f), 0.0f);
        grip(h, 0, { -0.205f, -0.03f, 0.03f }, { 0.0f, 0.15f, -1.0f }, { 1.0f, 0.0f, 0.0f }, 0.7f);
        grip(h, 1, { 0.205f, -0.03f, 0.03f }, { 0.0f, 0.15f, -1.0f }, { -1.0f, 0.0f, 0.0f }, 0.7f);
        break;
    case npc::Item::Cup: {
        const glm::vec3 low = C + glm::vec3(0.17f, -0.30f, -0.23f), mouth = C + glm::vec3(0.035f, 0.30f, -0.135f);
        const float d = drink * drink * (3.0f - 2.0f * drink);
        h.M = frame(glm::mix(low, mouth, d), 0.95f * d);
        grip(h, 1, { 0.046f, -0.005f, 0.0f }, { -0.25f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f }, 0.9f);
        break; }
    case npc::Item::Bag:
        h.M = frame(C + glm::vec3(0.235f, -0.78f, 0.03f), 0.0f);
        grip(h, 1, { 0.0f, 0.255f, 0.0f }, { -0.35f, -0.25f, -1.0f }, { -1.0f, 0.0f, 0.0f }, 1.0f);
        break;
    case npc::Item::Toolbox:
        h.M = frame(C + glm::vec3(0.255f, -0.79f, 0.0f), 0.0f);
        grip(h, 1, { 0.0f, 0.23f, 0.0f }, { -0.30f, -0.20f, -1.0f }, { -1.0f, 0.0f, 0.0f }, 1.0f);
        break;
    case npc::Item::Phone: {
        const float l = look * look * (3.0f - 2.0f * look);
        h.M = frame(glm::mix(C + glm::vec3(0.16f, -0.32f, -0.12f), C + glm::vec3(0.07f, -0.02f, -0.30f), l), glm::mix(-0.2f, -0.75f, l));
        grip(h, 1, { 0.0f, -0.035f, -0.02f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, 0.75f);
        h.read = l > 0.5f;
        break; }
    case npc::Item::Binoculars:
    case npc::Item::Camera: {
        // (up to the eyes in both hands, the barrels or the lens forward - the frame's +y turned to -z; lowered, in the
        //  right hand at the waist)
        const float l = look * look * (3.0f - 2.0f * look);
        const bool cam = item == uint8_t(npc::Item::Camera);
        const glm::vec3 eyes = C + glm::vec3(cam ? 0.035f : 0.0f, 0.43f, cam ? -0.10f : -0.16f), low = C + glm::vec3(0.17f, -0.30f, -0.12f);
        h.M = frame(glm::mix(low, eyes, l), glm::mix(-0.6f, -1.5708f, l));
        if (l > 0.5f) {
            grip(h, 0, { cam ? -0.02f : -0.058f, cam ? 0.10f : 0.01f, cam ? -0.045f : 0.0f }, { 0.0f, 0.0f, 1.0f }, { cam ? 0.0f : 1.0f, cam ? 0.0f : 0.0f, cam ? 1.0f : 0.0f }, 0.8f);
            grip(h, 1, { cam ? 0.075f : 0.058f, cam ? 0.0f : 0.01f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { -1.0f, 0.0f, 0.0f }, 0.85f);
        } else grip(h, 1, { cam ? 0.075f : 0.058f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { -1.0f, 0.0f, 0.0f }, 0.85f);
        break; }
    case npc::Item::Tablet:
    case npc::Item::Clipboard: {
        // (held on the left forearm, the board's lower left corner in the hand; up to be read)
        const float l = look * look * (3.0f - 2.0f * look);
        const bool tab = item == uint8_t(npc::Item::Tablet);
        h.M = frame(glm::mix(C + glm::vec3(-0.16f, -0.36f, -0.16f), C + glm::vec3(-0.03f, -0.13f, -0.30f), l), glm::mix(-0.35f, -0.85f, l));
        grip(h, 0, { tab ? -0.105f : -0.095f, tab ? -0.05f : -0.11f, -0.012f }, { 0.55f, 0.45f, 0.0f }, { 0.0f, 0.0f, 1.0f }, 0.65f);
        h.read = l > 0.5f;
        break; }
    default: break;
    }
    return h;
}

// The item set down at `place` (model space: where its bottom is), standing upright; a board, a
// tablet or a phone lying flat.
inline glm::mat4 set_down(uint8_t item, glm::vec3 place) {
    const bool flat = item == uint8_t(npc::Item::Clipboard) || item == uint8_t(npc::Item::Tablet) || item == uint8_t(npc::Item::Phone);
    glm::mat4 M = glm::translate(glm::mat4(1.0f), place + glm::vec3(0.0f, half_height(item), 0.0f));
    if (flat) M = M * glm::rotate(glm::mat4(1.0f), -1.5708f, glm::vec3(1.0f, 0.0f, 0.0f));
    return M;
}

// What each shown body carries this frame (draw_npc_bodies draws it): the item and its frame in
// the body's model space; and each body's chest last frame.
struct Shown { uint8_t item = 0; glm::mat4 M{1.0f}; uint32_t id = 0; glm::vec3 chest{0.0f}; bool chest_ok = false;
               uint8_t tool = 0; bool tool_ok = false; glm::mat4 T[2]{ glm::mat4(1.0f), glm::mat4(1.0f) }; };      // tool: 1 broom, 2 rake, 3 the marshaller's wands (T: where, model space, from the posed hands)
// TOOLS (2026-11-29): a broom, a rake - a shaft through both hands down to the ground, its
// origin the ground end, +y up the shaft - and a marshaller's wand, its origin in the fist.
constexpr Piece kBroom[] = { { 1, { 0.0f, 0.74f, 0.0f }, { 0.014f, 0.74f, 0.014f }, { 0.45f, 0.33f, 0.18f }, 0.0f },
                             { 0, { 0.0f, 0.045f, 0.0f }, { 0.36f, 0.05f, 0.06f }, { 0.50f, 0.10f, 0.06f }, 0.0f },
                             { 0, { 0.0f, -0.03f, 0.0f }, { 0.35f, 0.10f, 0.045f }, { 0.62f, 0.52f, 0.30f }, 0.0f } };
constexpr Piece kRake[] = { { 1, { 0.0f, 0.80f, 0.0f }, { 0.013f, 0.80f, 0.013f }, { 0.45f, 0.33f, 0.18f }, 0.0f },
                            { 0, { 0.0f, 0.03f, 0.0f }, { 0.42f, 0.02f, 0.02f }, { 0.10f, 0.10f, 0.11f }, 0.0f },
                            { 0, { 0.0f, -0.01f, 0.03f }, { 0.42f, 0.06f, 0.008f }, { 0.10f, 0.10f, 0.11f }, 0.0f } };
constexpr Piece kWand[] = { { 1, { 0.0f, 0.0f, 0.0f }, { 0.017f, 0.07f, 0.017f }, { 0.03f, 0.03f, 0.03f }, 0.0f },
                            { 1, { 0.0f, 0.24f, 0.0f }, { 0.022f, 0.17f, 0.022f }, { 0.95f, 0.30f, 0.03f }, 0.6f } };

}  // namespace carry
static carry::Shown g_carry_shown[kNpcBodies];      // (per shown body: npc_pose fills it, draw_npc_bodies draws it)
// (THE WAY AHEAD FOR THE BODY - npc_pose: what it costs, VIBE_LOG_NPC_TURN)
struct TurnCost { uint64_t log_frame = 0; double ns = 0.0; uint64_t n = 0, planned = 0; double upd_ms = 0.0; uint64_t upd_n = 0, searches = 0; };
static TurnCost g_turn_cost;
static uint32_t g_turn_searches[kNpcBodies] = {};

// HOW SOMEBODY WHO IS SHOT GOES DOWN. Not a doll thrown by the shot: the body first REACTS - a
// clip made for where the shot struck and what the person was doing (text to motion,
// docs/animation/actions.md "Death") - and at the moment that reaction loses its balance the
// physics takes the body, each part moving as the clip moved it (corpse_spawn's part_velocity),
// and lets it fall on whatever is there. `hand`: seconds into the clip at which the hips have
// begun to drop (from the take's own numbers; the clips are cut to begin at the reaction).
namespace {
// (2026-12-09, the owner: "people still fly through the air when hit by a gun"; vibe_animbench <asset> arms =<clip>: the
//  hips every 0.1 s.) Two takes carry the body through the air, and the physics took it over in that flight:
//    shot_front  (the chest from the front: three shots in four) stands and staggers for 1.2 s, then flings the hips 2.2 m
//                back in half a second (6.5 m/s) and drops them 0.85 m in a tenth (1.6 - 1.7 s): handed over at 1.63, in
//                mid-flight - a body thrown back by one bullet. Now at 1.15 s, while it still staggers (the hips 0.82 m up,
//                0.1 m back, under 1.5 m/s): the physics lets it fall where it stands.
//    shot_run    begins with the hips 2.72 m over the ground and goes 5.1 m in 0.6 s, falling from that height: no clip
//                (`play` false) - the physics at once, with the runner's own speed (shot_start_velocity), tumbles him.
struct ShotClip { const char* name; float hand; bool play = true; };
const ShotClip kShotFront = { "shot_front", 1.15f };      // staggers back, collapses on the back (was 1.63: above)
const ShotClip kShotGut   = { "shot_gut",   1.07f };      // doubles over, to the knees, forward
const ShotClip kShotSpin  = { "shot_spin",  1.00f };      // spun round by a shoulder hit
const ShotClip kShotBack  = { "shot_back",  0.73f };      // thrown forward on the face
const ShotClip kShotHead  = { "shot_head",  0.63f };      // limp at once, straight down
const ShotClip kShotLeg   = { "shot_leg",   0.77f };      // the leg gives way, down sideways
const ShotClip kShotRun   = { "shot_run",   0.43f, false };      // trips at a run, tumbles (not played: above)
const ShotClip kShotWalk  = { "shot_walk",  1.30f };      // stops, staggers, collapses
// (2026-11-27, vibe_prompts/shot2.txt: shot_knees s37 frames 28 - 96, shot_side s11 frames 36 - 88)
const ShotClip kShotKnees = { "shot_knees", 1.80f };      // the knees buckle, a moment kneeling, then forward on the face
const ShotClip kShotSide  = { "shot_side",  1.07f };      // struck on the right of the chest: staggers right and back, down on that side
}

// Which reaction: by where the shot struck (head, legs, trunk), from which side (the bolt's
// direction against the way the person faces) and how fast the person was moving. The same on
// every machine: all of it comes from the hit that was sent and the person's own state.
// (2026-11-27) By WHERE on the body as well: a shot high on one side of the chest - a
// shoulder - spins the body round that side; a leg gives way on its own side; a chest from the
// front throws it back, the gut doubles it over; and every clip is then played left for right
// when the shot came from the other side than the take's (npc_shot_plan).
// Kinds of the plan: how the direction is fitted after the clip is chosen.
enum ShotFit : int { kFitNone = 0, kFitPush = 1, kFitTowardShooter = 2, kFitLegSide = 3, kFitSpin = 4, kFitSideHit = 5 };
struct ShotPick { const ShotClip* clip; int fit; float knock; };
static ShotPick pick_shot_clip(float height, float lateral, bool from_front, float speed, uint32_t id) {
    const bool shoulder = height > 1.20f && std::abs(lateral) > 0.13f;
    if (height > 1.50f && !shoulder) return { &kShotHead, kFitNone, 0.15f };
    if (speed > 2.4f) return { &kShotRun, kFitNone, 0.25f };
    if (height < 0.75f) return { &kShotLeg, kFitLegSide, 0.30f };
    if (shoulder) return { &kShotSpin, kFitSpin, 0.35f };
    if (!from_front) return { &kShotBack, kFitPush, 0.40f };
    if (speed > 0.5f) return { &kShotWalk, kFitPush, 0.35f };
    // (the chest a hand or more off the middle, below the shoulder: down on that side - the take is
    //  struck on the right, played left for right for the left)
    if (height >= 1.05f && std::abs(lateral) > 0.09f && id % 2u == 0u) return { &kShotSide, kFitSideHit, 0.35f };
    if (height < 1.05f) return id % 3u == 0u ? ShotPick{ &kShotFront, kFitPush, 0.40f }
                             : id % 3u == 1u ? ShotPick{ &kShotKnees, kFitTowardShooter, 0.20f } : ShotPick{ &kShotGut, kFitTowardShooter, 0.25f };
    return id % 4u == 0u ? ShotPick{ &kShotGut, kFitTowardShooter, 0.25f } : ShotPick{ &kShotFront, kFitPush, 0.45f };
}
// What the takes do by their prompts (vibe_prompts/shot.txt), for when a clip's own travel is
// too small to tell: model space (x right, -z forward), and the turn (+ = to the left).
static void shot_clip_authored(const char* name, glm::vec3& travel, float& yaw) {
    const std::string n(name);
    travel = glm::vec3(0.0f); yaw = 0.0f;
    if (n == "shot_front" || n == "shot_walk") travel = glm::vec3(0.0f, 0.0f, 1.0f);       // back
    else if (n == "shot_gut" || n == "shot_back" || n == "shot_run") travel = glm::vec3(0.0f, 0.0f, -1.0f);
    else if (n == "shot_leg") travel = glm::vec3(1.0f, 0.0f, 0.0f);                        // to the right (the right leg)
    else if (n == "shot_side") travel = glm::vec3(0.6f, 0.0f, 0.8f);                       // right and back
    else if (n == "shot_knees") travel = glm::vec3(0.0f, 0.0f, -1.0f);                     // forward
    else if (n == "shot_spin") yaw = 1.0f;                                                 // to the left (the left shoulder)
}

void VulkanEngine::npc_dying_pose(float dt) {
    if (npc_dying_.empty() || body_bones_.empty() || !anim_set_.ok()) { npc_dying_.clear(); return; }
    dt = glm::clamp(dt, 1e-4f, 0.1f);
    const anim::IAnimationRuntime& rtm = *anim_set_.runtime;
    for (size_t i = 0; i < npc_dying_.size();) {
        NpcDying& d = npc_dying_[i];
        if (d.fresh) { d.fresh = false; ++i; continue; }      // (posed this frame already, as it stood)
        d.t += dt;
        anim::CharacterAnimationInput in = d.in;
        in.dt = dt;
        in.action_clip = d.clip;
        in.action_time = std::min(d.t, rtm.clip(d.clip).duration);
        in.action_in_place = false; in.action_warp = false; in.action_warp_full = false;
        in.action_warp_from_start = false; in.action_end_at_origin = false;
        in.velocity = in.desired_velocity = glm::vec3(0.0f);
        in.has_look_at = false; in.teleported = false; in.seated = false;
        face_toward(d.av, kEmotions[kEPain], std::max(dt, 1e-3f));          // (shot: the face of it)
        in.face_jaw = std::max(d.av.face[5], 0.0f); in.face_brow = d.av.face[6]; in.face_lid = d.av.face[7];
        // (of the life layers only the posture stays; what was going on lets go by itself)
        in.life_on_clip = false; in.fidgets = 0.0f; in.layer_clip = anim::kNoClip; in.action_mirror = d.mirror;
        in.lod = std::min(d.av.lod, 1);
        // (turned the way the shot pushed, over the first third of a second: about where it stood)
        if (std::abs(d.turn) > 1e-3f) {
            const glm::vec3 o(d.model0[3]);
            const float k = glm::smoothstep(0.0f, 0.35f, d.t);
            d.model = glm::translate(glm::mat4(1.0f), o) * glm::rotate(glm::mat4(1.0f), d.turn * k, glm::vec3(0.0f, 1.0f, 0.0f)) *
                      glm::translate(glm::mat4(1.0f), -o) * d.model0;
        }
        d.av.palette_prev = d.av.palette;
        d.av.palette = -1;
        // ON THE BODY IT IS DRAWN WITH (2026-12-09, the owner: "when shooting someone the person is flying through the air").
        // The reaction was posed with pose_character: the SOLDIER's joints (build 0) - and drawn with the person's own
        // mesh. On a build the skin hung off the wrong joints for the whole reaction (0.4 - 1.8 s), and a MetaHuman's own
        // rows (twists, the spine's and neck's joints between) were never written: whatever lay in the palette there - the
        // body lay stretched out flat in the air a metre up until the physics took it. Now as the living pose is made
        // (npc_pose): on its build, the limb guard on. VIBE_TEST_DYING_BUILD0=1: as before, to show the fault.
        {
            static const bool kBuild0 = std::getenv("VIBE_TEST_DYING_BUILD0") != nullptr;
            static const anim::limb::World kAlone{};
            PoseJob job{ d.av.animator.get(), &in, 1.0f };
            pose_update_all(&job, 1);
            // (SWAY, review 2026-12-10: in the outfit it wears, carried by the body - key 0, as ragdoll.cpp. Without a context the
            //  rows of loose cloth were the identity's FIRST outfit's: a uniform's or a dress's were zero or another person's)
            SwayCtx sway_c;
            if (sway_ctx(0, d.av.build, d.av.person, d.av.dress, d.model, 0.0f, false, sway_c)) sway_pending_ = &sway_c;
            if (kBuild0) pose_finish(*d.av.animator, in, &d.av.palette, &d.av.pose_rows);
            else pose_finish(*d.av.animator, in, &d.av.palette, &d.av.pose_rows, d.av.build, limb_guard_weight(glm::vec3(d.model[3]) + glm::vec3(0.0f, 0.9f, 0.0f)) > 0.0f ? &kAlone : nullptr);
            sway_pending_ = nullptr;
        }
        glm::vec3 now[kCorpseParts];
        const bool have = corpse_part_centres(d.model, now);
        if (have && d.hit_part < 0) {        // (the part the shot struck, in the first pose: it is followed from here)
            float best = 1e9f;
            for (int k = 0; k < kCorpseParts; ++k) { const float dd = glm::distance(now[k], d.hit_pos); if (dd < best) { best = dd; d.hit_part = k; } }
        }
        // Each part's velocity, every frame: a step longer than a body moves in a frame is a jump of the pose and hands on the
        // frame before's; upward and in all no faster than a body that buckles (npc/hit_physics.h handover_velocity - was
        // (now - prev) / dt capped at 7 m/s: a pose that jumped in the last frame threw every part at the cap).
        glm::vec3 vel[kCorpseParts];
        {
            int jumps = 0;
            for (int k = 0; k < kCorpseParts; ++k) {
                bool j = false;
                vel[k] = d.have_prev && have ? hit::handover_velocity(now[k], d.parts_prev[k], dt, d.vel_prev[k], d.have_vel, &j) : glm::vec3(0.0f);
                jumps += j;
            }
            static const bool log_fly = std::getenv("VIBE_LOG_RAG_FLY") != nullptr;
            if (jumps && log_fly)
                log::warnf("[rag-fly] the reaction's pose jumped: %d of %d parts moved more than %.0f cm in one frame, %.2f s into %s (lod %d, dt %.3f), the pelvis %.2f m",
                           jumps, kCorpseParts, double(hit::kPoseJump * 100.0f), double(d.t), rtm.clip(d.clip).name.c_str(), int(d.av.lod), double(dt), double(glm::distance(now[0], d.parts_prev[0])));
            if (d.have_prev && have && !jumps) { for (int k = 0; k < kCorpseParts; ++k) d.vel_prev[k] = vel[k]; d.have_vel = true; }
        }
        if (d.t >= d.hand || !have) {
            // The physics' from here: every part goes on as the clip moved it (as above), and the shot itself adds nothing -
            // the reaction was the clip.
            glm::mat4 vi = d.view_inv;
            if (have) vi[3] = glm::vec4(now[2], 1.0f);        // (the head, where it is now)
            // (and the shot's own push, on the part it struck as that part is now: the fall goes on the way it was driven)
            const glm::vec3 at = have && d.hit_part >= 0 ? now[d.hit_part] : d.hit_pos;
            d.av.prev_model = d.av.model;      // (what was drawn last frame, with d.av.palette_prev: the body keeps its look and motion)
            // (2026-12-03: the bullet's own momentum, one bullet's - npc/hit_physics.h; d.knock was a share of a hand-picked shove)
            CorpseBlow bl; bl.walk = glm::length(glm::vec2(d.in.velocity.x, d.in.velocity.z));
            corpse_spawn(d.model, vi, glm::vec3(0.0f), at, d.hit_dir, 1.0f, vel, &d.av, &bl);
            npc_dying_.erase(npc_dying_.begin() + ptrdiff_t(i));
            continue;
        }
        for (int k = 0; k < kCorpseParts; ++k) d.parts_prev[k] = now[k];
        d.have_prev = true;
        d.av.prev_model = d.av.model; d.av.model = d.model;
        d.av.eye = now[2];
        d.av.view_inv = d.view_inv; d.av.view_inv[3] = glm::vec4(now[2], 1.0f);
        d.av.mesh_lod = body_mesh_lod(d.av.eye, d.av.mesh_lod);
        d.av.drawn = d.av.palette >= 0;
        ++i;
    }
}

// The top of a solid thing under somebody's feet (a slab, a deck, a step: from a step over them to a step under), or
// npc::kNoSolid. One ray for the feet that are drawn (npc_feet_on_ground_impl) and the walkers of the NPC world (set_floor).
static float npc_solid_under(const PhysicsWorld* physics, glm::vec3 feet) {
    if (!physics) return npc::kNoSolid;
    const PhysicsWorld::RayHit h = physics->raycast(feet + glm::vec3(0.0f, npc::kFootProbeUp, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), npc::kFootProbeUp + npc::kFootReach);
    return h.hit && h.distance > 0.03f && !h.dynamic ? h.position.y : npc::kNoSolid;
}

// The open land as the NPC world's hikers know it (npc.h set_ground): the ground's height, and
// where somebody on foot can be - above the water, not on a slope of more than about 35 degrees,
// not within 9 m of a highway's middle, not under a roof (a building).
void VulkanEngine::npc_set_ground() {

    if (!npc_) return;
    npc_->set_ground(
        [this](float x, float z) { return people_ground(x, z); },       // (the ground, and the paved pads laid on it with their edges as they are seen: jeep.cpp)
        [this](float x, float z) {
            const float h = sample_terrain_height(x, z);
            if (h < rt_.water_level + 0.35f) return false;
            const float e = 1.5f;
            const float gx = sample_terrain_height(x + e, z) - sample_terrain_height(x - e, z);
            const float gz = sample_terrain_height(x, z + e) - sample_terrain_height(x, z - e);
            if (gx * gx + gz * gz > (2.0f * e * 0.70f) * (2.0f * e * 0.70f)) return false;
            if (world_highway_distance(x, z) < 9.0f) return false;
            for (const Shelter& s : shelters_)
                if (x > s.lo.x - 2.0f && x < s.hi.x + 2.0f && z > s.lo.y - 2.0f && z < s.hi.y + 2.0f) return false;
            return true;
        });
    // (what a walker on a navmesh path stands on beside the ground: the same ray as npc_feet_on_ground_impl's)
    npc_->set_floor([this](glm::vec3 feet) { return npc_solid_under(physics_.get(), feet); });
    // The shuttle bus (npc.cpp "THE BUS"): a stop where the airfield's road meets the coast road and
    // one by the launch pad's car park; who gets out goes to the airfield's gate, or to the car
    // park and the pavilion. Three buses round the 12 km course: one at a stop every five minutes.
    // (2026-12-03: a third place, where the mine's haul road leaves the coast road - bus_stop_hints, highway_furniture.cpp;
    //  who gets out there walks up the haul road's verge. The NPC world takes any number of places.)
    {
        glm::vec3 mine_work(0.0f);
        const std::vector<glm::vec2> hints = bus_stop_hints(rt_.water_level, &mine_work);
        std::vector<glm::vec3> stops{ glm::vec3(hints[0].x, 66.0f, hints[0].y), glm::vec3(hints[1].x, 36.0f, hints[1].y) };      /* (internal.h; clear of the car park ramp at z 730 .. 738) */
        std::vector<glm::vec3> dests{ glm::vec3(1462.0f, 66.1f, -430.0f), glm::vec3(launch_gate_.x - 4.0f, launch_gate_.y, launch_gate_.z + 5.5f) };
        if (hints.size() > 2) { stops.push_back(glm::vec3(hints[2].x, mine_work.y, hints[2].y)); dests.push_back(mine_work); }
        // (signs round 2: the mine's stop has a bus bay - highway.h Junction kBay; its kerb stands at the bay's back edge,
        //  3.2 m further out than a stop at the lane's edge, whose platform laps 0.2 m onto the shoulder)
        std::vector<float> bays(stops.size(), 0.0f);
        { glm::vec2 ms; bool bay = false; if (hints.size() > 2 && highway::mine_stop(ms, &bay) && bay) bays[2] = highway::kBayDepth + 0.2f; }
        // (2026-12-10: and the stops of the places' roads files - highway::bus_places, engine/place_roads.h `busstop`: the
        //  shopping centre's on the coast road. Its riders go in at the centre's doors, by the pavement and the zebras:
        //  places/crossings.cpp mall_bus_routes. VIBE_NO_MALL_BUS=1: the bus does not stop there.)
        int mall_place = -1;
        if (!std::getenv("VIBE_NO_MALL_BUS"))      // VIBE_NO_MALL_BUS=1: the bus does not stop at the shopping centre (three places, as before)
            for (const highway::BusPlace& b : highway::bus_places()) {
                const bool mall = b.id.find("mall") != std::string::npos || b.id == "coast";
                const glm::vec3 mo = places::home().origin("mall", glm::vec3(0.0f));
                if (mall && mo != glm::vec3(0.0f)) mall_place = int(stops.size());
                stops.push_back(glm::vec3(b.at.x, car_ground(b.at.x, b.at.y), b.at.y));
                dests.push_back(mall && mo != glm::vec3(0.0f) ? mo + glm::vec3(0.0f, 0.2f, 9.0f * mall_park::kTurn) : b.dest.y != 0.0f ? b.dest : glm::vec3(b.dest.x, car_ground(b.dest.x, b.dest.z), b.dest.z));
                bays.push_back(b.bay ? highway::kBayDepth + 0.2f : 0.0f);
                log::infof("[npc] the bus stops at %s too: (%.0f, %.0f)%s", b.id.c_str(), double(b.at.x), double(b.at.y), b.bay ? ", a lay-by either side" : "");
            }
        npc_->set_bus(std::move(stops), std::move(dests), 3, std::move(bays));
        // (2026-12-10: the refuges of the places' crossings that lie on the course - the shopping centre's bus stop zebra: the
        //  lanes run 0.3 m further out beside its island, npc::World::set_islands. The island: the zebra and 5 m either side.)
        {
            const glm::vec3 mo = places::home().origin("mall", glm::vec3(0.0f));
            std::vector<glm::vec3> at; std::vector<float> reach;
            if (mo != glm::vec3(0.0f) && !std::getenv("VIBE_NO_PLACE_PACKAGES"))
                for (const place_marks::Mark& m : place_marks_read("pkg:mall/mall.col", mo))
                    if (m.kind == "crossing" && m.refuge && world_highway_distance(m.p.x, m.p.z) < 2.0f) { at.push_back(m.p); reach.push_back(0.5f * m.b + 5.0f); }
            if (!at.empty()) log::infof("[npc] %zu refuge island(s) by the roads: the course's lanes move out 0.3 m beside those on it", at.size());
            npc_->set_islands(std::move(at), std::move(reach));
        }
        if (mall_place >= 0) npc_->set_bus_routes(mall_place, mall_bus_routes(), true);
    }       /* (the launch site's: in at the gate, past the south booth) */       // (three each way)
}

// THE FEET'S HEIGHT (2026-12-04, npc/foot_height.h: "people floating a bit above the ground. like 10 or 20 cm").
// The simulation's height says which level somebody is on; here everybody who stands, walks, works or runs
// within 150 m of the eye is put on what lies under them: the ground people stand on (people_ground) or the
// top of a solid thing under the feet. One place for everybody of the NPC world - the people of a site's
// file no longer stand at the height the file's author guessed for the ground beside the model.
// VIBE_NO_FOOT_GROUND=1: as before (to compare).
// THE LAND CLOSE UP (2026-12-04, second round; npc/foot_height.h, vk_engine/ground_close.h): who stands on open
// land within the close relief's reach (26 m of the eye at home; 60 m away from home, where the drawn land has
// more octaves than the nine people walk on) stands on the land AS DRAWN there - the mean under the footprint,
// worked out again only when he has moved 3 cm or the eye a metre (`close`: (x, z, what people stand on there,
// metres from the eye) -> the drawn land, or kNoSolid where that is not the land). VIBE_NO_FOOT_RELIEF=1: without.
static void npc_feet_on_ground_impl(std::vector<npc::View>& views, float dt, const glm::vec3& eye, const PhysicsWorld* physics,
                                    const std::function<float(float, float)>& ground,
                                    const std::function<float(float, float, float, float)>& close) {
    static const bool off = std::getenv("VIBE_NO_FOOT_GROUND") != nullptr, no_relief = std::getenv("VIBE_NO_FOOT_RELIEF") != nullptr;
    if (off) return;
    struct Near { float x = 1e9f, z = 1e9f, ed = 1e9f, h = npc::kNoSolid; };
    static std::vector<float> shown;
    static std::vector<Near> near_c;
    if (shown.size() < size_t(npc::kMaxViews)) { shown.assign(size_t(npc::kMaxViews), npc::kNoSolid); near_c.assign(size_t(npc::kMaxViews), Near{}); }
    for (size_t i = 0; i < views.size() && i < shown.size(); ++i) {
        npc::View& v = views[i];
        const bool on_foot = v.kind == npc::Kind::Person && !v.hidden && v.act == npc::Act::None &&
                             (v.pose == npc::Pose::Stand || v.pose == npc::Pose::Walk || v.pose == npc::Pose::Work || v.pose == npc::Pose::Run);
        const float ed = glm::distance(v.pos, eye);
        if (!on_foot || ed > 150.0f) { shown[i] = npc::kNoSolid; near_c[i] = Near{}; continue; }
        const float solid = npc_solid_under(physics, v.pos);
        const float g = ground(v.pos.x, v.pos.z);
        float cl = npc::kNoSolid;
        if (!no_relief && close && ed < 60.0f) {
            Near& n = near_c[i];
            if (std::abs(n.x - v.pos.x) > 0.03f || std::abs(n.z - v.pos.z) > 0.03f || std::abs(n.ed - ed) > 1.0f) {
                n.x = v.pos.x; n.z = v.pos.z; n.ed = ed;
                n.h = close(v.pos.x, v.pos.z, g, ed);
                if (n.h > npc::kNoSolid * 0.5f) {
                    const float r = npc::kFootprint;
                    float s[4]; const float ox[4] = { r, -r, 0.0f, 0.0f }, oz[4] = { 0.0f, 0.0f, r, -r };
                    for (int k = 0; k < 4; ++k) { s[k] = close(v.pos.x + ox[k], v.pos.z + oz[k], ground(v.pos.x + ox[k], v.pos.z + oz[k]), ed); if (s[k] <= npc::kNoSolid * 0.5f) s[k] = n.h; }
                    n.h = npc::footprint_mean(n.h, s[0], s[1], s[2], s[3]);
                }
            }
            cl = n.h;
        } else near_c[i] = Near{};
        shown[i] = npc::foot_follow(shown[i], npc::foot_height_close(v.pos.y, g, solid, cl), dt);
        v.pos.y = shown[i];
    }
}

void VulkanEngine::npc_tick(float dt) {
    // VIBE_LOG_NPC_COST=1 (npc/cost.h): every 600 frames what each NPC system cost a frame, mean and worst, and the
    // agents per level of simulation. A frame of the meter runs from here to here (=<n>: every n frames).
    {
        static const int every = [] { const char* e = std::getenv("VIBE_LOG_NPC_COST"); const int v = e ? std::atoi(e) : 0; npc::cost::enable(e != nullptr); return v > 1 ? v : 600; }();
        std::string line;
        if (npc::cost::end_frame(line, every)) log::infof("%s", line.c_str());
    }
    static_assert(sizeof(npc_gone_) / sizeof(npc_gone_[0]) >= size_t(npc::kMaxViews) && sizeof(npc_nodriver_) / sizeof(npc_nodriver_[0]) >= size_t(npc::kMaxViews), "a place for every agent");
    // Made once the road and the station are there (the road is built on another thread).
    if (!npc_) {
        static const bool no_npc = std::getenv("VIBE_NO_NPC") != nullptr;
        if (!highway::ready() || station_pos_ == glm::vec3(0.0f) || no_npc) return;
        npc_ = std::make_unique<npc::World>();
        // THE CROWD (npc/crowd.h): what is between a threat and somebody's ear - the sound environment's
        // probe (sound_env.cpp: the land, buildings, solids, trees), less what belongs to the listener's own
        // place (the player's car cabin or room is not the NPC's). The mean of its two bands, dB.
        npc_->set_hearing([this](glm::vec3 from, glm::vec3 ear) {
            const sound_occl::Result r = sound_occlusion(ear, from);
            float lo = r.lo_db, hi = r.hi_db;
            if (r.what & sound_occl::kInCabin) { lo -= sound_occl::kCabinClosed.lo_db; hi -= sound_occl::kCabinClosed.hi_db; }
            if (r.what & sound_occl::kInRoom) { lo -= sound_occl::kRoom.lo_db; hi -= sound_occl::kRoom.hi_db; }
            return std::max(0.0f, 0.5f * (lo + hi));
        });
        if (!npc_->load_site("assets/gasstation/gasstation.nav", station_pos_))
            log::warnf("[npc] assets/gasstation/gasstation.nav missing - no people at the station (blender -b --python tools/gasstation/make_gasstation.py)");
        npc::Road road;
        road.length = highway::course_length();
        // (the course is points 20 m apart: the direction is taken over a car length, so that
        //  a car turns through a bend instead of at its corners)
        road.at = [](float s, glm::vec3& pos, glm::vec2& dir) {
            glm::vec3 a, b; glm::vec2 d;
            if (!highway::point_along(s, pos, dir) || !highway::point_along(s - 5.0f, a, d) || !highway::point_along(s + 5.0f, b, d)) return false;
            const glm::vec2 ab(b.x - a.x, b.z - a.z);
            if (glm::dot(ab, ab) > 1e-4f) dir = glm::normalize(ab);
            pos.y -= highway::cross_fall(1.9f);
            return true;
        };
        npc_->set_road(npc::road_table(road));      // (a table of it, a sample a metre: npc/road_table.h - the function above is 2 us a question)
        // The pavilion by the launch pad and the pad itself: people of their own, who are only
        // there while a player is near (npc.cpp "THE ADDED SITES"). VIBE_NO_CROWD=1: without them.
        if (!std::getenv("VIBE_NO_CROWD") && launch_site_placed_) {
            const bool office = office_pos_ != glm::vec3(0.0f) && npc_->add_site("assets/office/office.nav", office_pos_);
            const bool pad = npc_->add_site("assets/rocket/site.nav", launch_pad_);
            if (!office) log::warnf("[npc] assets/office/office.nav missing - nobody in the pavilion (blender -b --python tools/office/make_office.py)");
            if (!pad) log::warnf("[npc] assets/rocket/site.nav missing - nobody on the launch pad");
            // the launch site's gate (rocket.cpp place_parking): its guards
            if (launch_gate_ != glm::vec3(0.0f) && !npc_->add_site("assets/rocket/gate.nav", launch_gate_)) log::warnf("[npc] assets/rocket/gate.nav missing - nobody at the launch site's gate");
            // The airfield's people (tools/airfield/make_airfield.py writes its nav): guards at the gate,
            // ground crew, pilots in the briefing room. VIBE_NO_AIRFIELD=1: none.
            if (!std::getenv("VIBE_NO_AIRFIELD") && !npc_->add_site("assets/places/airfield/airfield.nav", glm::vec3(airfield::kOriginX, airfield::kLevel, airfield::kOriginZ)))
                log::warnf("[npc] the package airfield's airfield.nav missing - nobody on the airfield");
            // The quarry's workers (tools/quarry/make_quarry.py writes its nav; "dress worker": high-vis and hard hats).
            if (!std::getenv("VIBE_NO_QUARRY") && !npc_->add_site("assets/places/quarry/quarry.nav", glm::vec3(quarry::kOriginX, quarry::kF, quarry::kOriginZ)))
                log::warnf("[npc] assets/places/quarry/quarry.nav missing - nobody at the quarry");
            // The road works depot's people (tools/works/make_depot.py writes its nav; "dress worker"). VIBE_NO_WORKS_DEPOT=1: none.
            if (!std::getenv("VIBE_NO_WORKS_DEPOT") && !npc_->add_site("assets/places/works_depot/depot.nav", places::home().origin("works_depot", glm::vec3(works_depot::kOriginX, works_depot::kOriginY, works_depot::kOriginZ))))
                log::warnf("[npc] assets/places/works_depot/depot.nav missing - nobody at the road works depot");
            // Shoreside's residents (tools/residential/make_shoreside.py writes its nav): on the green's benches, standing
            // talking, walking the pavements - there only while a player is near, as every added site's. VIBE_NO_SHORESIDE=1: none.
            if (!std::getenv("VIBE_NO_SHORESIDE") && !npc_->add_site("assets/places/shoreside/shoreside.nav", places::home().origin("shoreside", glm::vec3(resi::kOriginX, resi::kOriginY, resi::kOriginZ))))
                log::warnf("[npc] assets/places/shoreside/shoreside.nav missing - nobody in the residential quarter");
            // The beach's people (tools/beach/make_beach.py writes its nav; npc/beach_day.h: who is there at which hour). VIBE_NO_BEACH=1: none.
            if (!std::getenv("VIBE_NO_BEACH") && !npc_->add_site("assets/places/beach/beach.nav", places::home().origin("beach", glm::vec3(beach::kOriginX, beach::kOriginY, beach::kOriginZ))))
                log::warnf("[npc] assets/places/beach/beach.nav missing - nobody on the beach");
            // The power station's guards and staff (tools/power/make_station.py writes its nav): soldiers at the gate's lock,
            // under the guard towers and along the ring road inside the fence. VIBE_NO_POWER=1: none.
            // LAST: a site's people are made in the order the sites are added - everybody else keeps the number he had.
            if (!std::getenv("VIBE_NO_POWER") && !npc_->add_site("assets/places/power_station/station.nav", places_origin_power()))
                log::warnf("[npc] the package power_station's station.nav missing - nobody at the power station");
            // THE SPOTTERS' VIEWPOINT (2026-12-07; a place package, assets/places/spotting - its nav is the package's): the caravan's
            // vendor, spotters with binoculars and cameras at the fence and on the ladders, people at the tables. After the power
            // station: everybody before keeps his number. VIBE_NO_SPOTTING=1 (or no packages): none.
            if (!std::getenv("VIBE_NO_SPOTTING") && !std::getenv("VIBE_NO_PLACE_PACKAGES")) {
                const std::string nav = res::resolve("pkg:spotting/spotting.nav");
                if (nav.empty() || !npc_->add_site(nav, places::home().origin(spotting::kId, spotting::kAt))) log::warnf("[npc] the spotters' viewpoint's nav (pkg:spotting/spotting.nav) missing - nobody there");
            }
            // THE SHOPPING CENTRE (2026-12-10, agent mall2; a place package, assets/places/mall - tools/mall/make_mall.py writes its nav):
            // clerks at the tills of its shops, the food court and the checkouts, shoppers from shop to shop, in the queues, at the
            // tables. After the viewpoint: everybody before keeps his number. VIBE_NO_PLACE=mall (or no packages): none.
            if (!std::getenv("VIBE_NO_PLACE_PACKAGES") && !place_package::hook_names(std::getenv("VIBE_NO_PLACE"), "mall")) {
                const std::string nav = res::resolve("pkg:mall/mall.nav");
                const glm::vec3 at = places::home().origin("mall", glm::vec3(0.0f));
                if (nav.empty() || at == glm::vec3(0.0f) || !npc_->add_site(nav, at)) log::warnf("[npc] the shopping centre's nav (pkg:mall/mall.nav) missing - nobody there");
            }
            // THE HOSPITAL'S STAFF (2026-12-10, agent "castfix"; the owner's tour: "hospital walkers are civilians, no medic"): the
            // hospital had no people of its own - paramedics only with an ambulance on a call. assets/hospital/people.nav (written by
            // hand): two groups on the walkway under the emergency entrance's canopy, "dress medic". After the shopping centre:
            // everybody before keeps his number. VIBE_NO_HOSPITAL=1: none.
            if (!std::getenv("VIBE_NO_HOSPITAL") && place_package::record("hospital")) {
                const glm::vec3 at = places::home().origin("hospital", glm::vec3(0.0f));
                if (at == glm::vec3(0.0f) || !npc_->add_site("assets/hospital/people.nav", at)) log::warnf("[npc] assets/hospital/people.nav missing - no staff at the hospital");
            }
        }
        // The soldiers' run: from the launch pad along the coast road (on its edge, the side the
        // castle lane leaves it) and up the lane to the castle's car park - and back.
        if (highway::line_count() > 1 && !std::getenv("VIBE_NO_RUNNERS")) {
            const std::vector<glm::vec3>& C = highway::line_points(0);
            const std::vector<glm::vec3>& L = highway::line_points(1);
            if (C.size() > 8 && L.size() > 2) {
                const int nC = int(C.size());
                auto nearest_i = [&](glm::vec2 q) { int b = 0; float bd = 1e18f; for (int i = 0; i < nC; ++i) { const float d = glm::distance(q, glm::vec2(C[size_t(i)].x, C[size_t(i)].z)); if (d < bd) { bd = d; b = i; } } return b; };
                const int ia = nearest_i(glm::vec2(1600.0f, 830.0f)), ib = nearest_i(glm::vec2(L.front().x, L.front().z));
                const int fwd = (ib - ia + nC) % nC, step = fwd <= nC - fwd ? 1 : -1, count = std::min(fwd, nC - fwd);
                const float edge = std::max(0.5f * highway::line_width(0) - 1.5f, 2.6f);
                auto beside = [&](int i, float sgn) {
                    const glm::vec3 a = C[size_t((i - step + nC) % nC)], b = C[size_t((i + step + nC) % nC)];
                    const glm::vec2 d = glm::normalize(glm::vec2(b.x - a.x, b.z - a.z) + glm::vec2(1e-6f, 0.0f));
                    glm::vec3 p = C[size_t(i)] + glm::vec3(-d.y, 0.0f, d.x) * (edge * sgn);
                    p.y -= highway::cross_fall(edge);
                    return p;
                };
                const float sgn = glm::distance(beside(ib, 1.0f), L.front()) < glm::distance(beside(ib, -1.0f), L.front()) ? 1.0f : -1.0f;
                std::vector<glm::vec3> run;
                for (int k = 0; k <= count; ++k) run.push_back(beside((ia + step * k + nC * 4) % nC, sgn));
                for (const glm::vec3& p : L) run.push_back(p);
                float len = 0.0f; for (size_t i = 1; i < run.size(); ++i) len += glm::distance(run[i - 1], run[i]);
                log::infof("[npc] the soldiers' run: %zu points, %.0f m, from (%.0f, %.0f) to (%.0f, %.0f)", run.size(), double(len), run.front().x, run.front().z, run.back().x, run.back().z);
                npc_->set_run_path(std::move(run));
            }
        }
        npc_set_ground();          // (the open land, for the hikers: before populate)
        npc_commute_set(*npc_, rt_.water_level);   // (the commuters: before populate - npc/commute.h)
        npc_beach_cars_set(*npc_);                 // (the beach guests' cars: before populate - npc/beach_cars.h)
        npc_->populate(20261124u);
        if (std::getenv("VIBE_TEST_SIREN")) npc_->set_sirens(true);      // (tests: every police car's siren on, and it stays on)
        // VIBE_NPC_WARM=<seconds>: so much of their life has passed already when the game starts
        // (tests: to be there at a chosen moment). With VIBE_LOG_NPC the moments a car turns in
        // to the station are logged on the way.
        if (const char* warm = std::getenv("VIBE_NPC_WARM")) {
            int at_site = npc_->census().cars_at_site;
            const int steps = int(std::atof(warm) / npc::kStep);
            for (int i = 0; i < steps; ++i) {
                npc_->update(npc::kStep);
                const int now = npc_->census().cars_at_site;
                if (now > at_site && std::getenv("VIBE_LOG_NPC")) log::infof("[npc] warm: a car turns in at %.1f s", double(i) * double(npc::kStep));
                at_site = now;
                if (std::getenv("VIBE_LOG_NPC"))                 // (and the moments somebody begins to sit down, get up, get in or out)
                    for (const npc::View& v : npc_->state())
                        if (v.kind == npc::Kind::Person && v.act != npc::Act::None && v.act_t < npc::kStep * 1.5f)
                            log::infof("[npc] warm: person %d begins act %d at %.1f s, at (%.1f, %.1f, %.1f) yaw %.2f", int(v.id), int(v.act), double(i) * double(npc::kStep), v.pos.x, v.pos.y, v.pos.z, v.yaw);
            }
        }
        npc_bodies_ = std::vector<MpAvatar>(size_t(kNpcBodies));
        const npc::World::Census c = npc_->census();
        log::infof("[npc] %d agents: %d people (%d in cars), %d cars; road %.0f m", npc_->agent_count(), c.people, c.hidden, c.cars, double(highway::course_length()));
    }
    // Not in another part of the planet (the site and the road are home's).
    if (!globe::current().home) { npc_views_.clear(); npc_cars_place(npc_views_, dt); for (MpAvatar& a : npc_bodies_) a.drawn = false; return; }
    // Multiplayer: the host's world is the world. A client takes in what the host sends and
    // only follows it (npc::World::apply makes it a replica); the host - and a machine that
    // plays alone - steps its own and tells the clients four times a second. A client that
    // has to take over (the host left) starts its world anew: a replica has only the picture.
    const net::Role role = net_ ? net_->role() : net::Role::Off;
    // (2026-12-03, protocol 26: THE SERVER MODULE - src/server, server_world.cpp. The host no longer sends the
    //  whole world as one block: each client gets its own packets of what is near it, with the lights, the
    //  booms and the sharks; a client shows them a little in the past, between two states, and steps nothing.)
    if (role == net::Role::Client) {
        static std::vector<npc::View> shown;
        signals_setup();                               // (the lights and the booms stand on a client too; the host says how)
        srv_client_take(*net_, dt, shown);
        npc_->show(shown);
        gates_space(srv().space(), -1.0f);
    } else if (npc_->replica()) {
        srv_host_gone();           // (what the old host told is forgotten: the next one's packets count anew)
        npc_set_ground();          // (the open land, for the hikers: before populate)
        npc_commute_set(*npc_, rt_.water_level);   // (the commuters: before populate - npc/commute.h)
        npc_beach_cars_set(*npc_);                 // (the beach guests' cars: before populate - npc/beach_cars.h)
        npc_->populate(20261124u);
        log::infof("[npc] the host is gone: this machine runs the world now");
    } else if (role == net::Role::Host) {
        std::vector<std::pair<uint32_t, glm::vec3>> cl;
        if (mp_) for (const MpAvatar& a : mp_->avatars) if (a.id && a.present) cl.push_back({ a.id, glm::vec3(a.st.px, a.st.py, a.st.pz) });
        { npc::cost::Scope cs_(npc::cost::Replication); srv_host_send(*net_, cl, npc_.get(), dt); }
    }
    // (VIBE_NPC_FAST=<n>: n times as fast - to watch an hour of their life in minutes)
    // (VIBE_NPC_FAST_UNTIL=<frame>: only up to that frame, then at their own pace - a capture of people who are
    //  already where their day takes them)
    static const float kFastSet = std::getenv("VIBE_NPC_FAST") ? float(std::atof(std::getenv("VIBE_NPC_FAST"))) : 1.0f;      // VIBE_NPC_FAST=<n>: n times as fast - to watch an hour of their life in minutes
    static const int kFastUntil = std::getenv("VIBE_NPC_FAST_UNTIL") ? std::atoi(std::getenv("VIBE_NPC_FAST_UNTIL")) : -1;      // VIBE_NPC_FAST_UNTIL=<frame>: VIBE_NPC_FAST only up to that frame (captures)
    const float kFast = (kFastUntil < 0 || int(frame_number_) < kFastUntil) ? kFastSet : 1.0f;
    // The players on foot, for the machine that steps the world: its cars do not drive into
    // them (npc::World::set_walkers) - which is also how a car on the road is made to stop, to
    // be taken. (VIBE_NPC_NO_WALKERS=1: the cars see nobody, as before.)
    if (!npc_->replica()) {
        static const bool kNoWalkers = std::getenv("VIBE_NPC_NO_WALKERS") != nullptr;
        std::vector<glm::vec3> feet;
        const float half = game::Player::kHalfExtents.y;
        if (!kNoWalkers) {
            // (who stands ON a vehicle and goes with it - engine/platform_carry.h - is not somebody in the road: the car
            //  under him braked for him, and crawled at 1.2 m/s for as long as he stood on its roof; 2026-12-04)
            if (!jeep_driving() && jeep_ride_ < 0 && !fly_mode_ && !platform::pending().carry.on) feet.push_back(player_.position - glm::vec3(0.0f, half, 0.0f));
            if (mp_) for (const MpAvatar& a : mp_->avatars)
                if (a.id && a.present && !a.seated && a.ride == 0 && !a.corpse) feet.push_back(glm::vec3(a.st.px, a.st.py - half, a.st.pz));
        }
        npc_->set_walkers(feet);
        // (and where every player is, on foot or not: the people of the pavilion and the pad are
        //  there while one of them is near)
        std::vector<glm::vec3> eyes;
        eyes.push_back(player_.position);
        std::vector<glm::vec2> eye_dirs;
        eye_dirs.push_back(glm::vec2(std::sin(player_.yaw), -std::cos(player_.yaw)));
        if (mp_) for (const MpAvatar& a : mp_->avatars) if (a.id && a.present) { eyes.push_back(glm::vec3(a.st.px, a.st.py, a.st.pz)); eye_dirs.push_back(glm::vec2(std::sin(a.st.yaw), -std::cos(a.st.yaw))); }
        npc_->set_eyes(eyes);
        npc_->set_eye_dirs(eye_dirs);
        signals_tick(dt);                      // (traffic lights: signals.cpp)
        npc_feed_obstacles();                  // (and the players' cars: the traffic keeps behind them and goes round them - jeep.cpp)
        { npc::cost::Scope cs_(npc::cost::Space); vspace_tick(feet, eyes, eye_dirs); }     // (one space for every vehicle: the players' cars and feet in it, every system given it - vehicle_space_world.cpp)
        // THE CROWD (npc/crowd.h): the bodies that lie (every ragdoll - the NPC world's dead, the players',
        // the soldiers'; the same body keeps its number) and the paramedics there, twice a second; a crash heard.
        static float crowd_feed = 0.0f;
        if ((crowd_feed -= dt) <= 0.0f) {
            crowd_feed = 0.5f;
            std::vector<npc::World::Body> bodies;
            for (const Corpse& c : corpses_) {
                if (!c.rag) continue;
                glm::vec3 p = c.p0[0]; glm::quat q = c.q0[0];
                if (physics_) physics_->ragdoll_part(c.rag, 0, p, q);
                bodies.push_back({ c.rag, p });
            }
            npc_->set_bodies(bodies);
            std::vector<glm::vec3> room;
            // (the ambulances' paramedics - medic_views: from npc::kMaxViews on - not the hospital's own staff, who wear the same uniform)
            for (size_t vi = size_t(npc::kMaxViews); vi < npc_views_.size(); ++vi) { const npc::View& v = npc_views_[vi]; if (v.kind == npc::Kind::Person && !v.hidden && npc::dress_of(v.look) == npc::Dress::Medic) room.push_back(v.pos); }
            npc_->set_make_room(room);
        }
        if (static uint32_t crash_seen = 0; cdmg_ && cdmg_->crash_seq != crash_seen) {
            crash_seen = cdmg_->crash_seq;
            npc_->threat(npc::Threat{ cdmg_->crash_p, npc::crowd::kCrashDb, npc::ThreatKind::Crash });
        }
    }
    // (VIBE_LOG_NPC: what the world's steps and the bodies' poses cost, as a mean over 300 frames)
    static double cost_step = 0.0, cost_pose = 0.0;
    const auto t_step = std::chrono::steady_clock::now();
    // VIBE_TEST_BEACH=<hour>[,<fair 0..1>[,<hours a minute>]]: the hour the NPC world is told (the beach's people keep hours: npc/beach_day.h) whatever the sky's clock says, how fine the day is, and how fast that hour runs on from there (0: it stands) - a morning's arrivals or an evening's leaving in one test run
    static const char* kBeachTest = std::getenv("VIBE_TEST_BEACH");
    float npc_hours = rt_.time_of_day, npc_fair = 1.0f - glm::clamp(env_->rain * 1.5f, 0.0f, 1.0f);
    if (kBeachTest) {
        static float ran = 0.0f;
        float h = 0.0f, fw = 1.0f, rate = 0.0f; const int n = std::sscanf(kBeachTest, "%f,%f,%f", &h, &fw, &rate);
        ran += dt * rate / 60.0f;
        if (n >= 1) npc_hours = std::fmod(h + ran, 24.0f);
        if (n >= 2) npc_fair = fw;
    }
    npc_->set_fair_weather(npc_fair);            // (few come to the beach in the rain)
    npc_->set_time_of_day(npc_hours);            // (the commuters' day: npc/commute.h; the beach's: npc/beach_day.h)
    g_npc_hours = npc_hours;                     // (and what the beach's guests wear on the way home: npc_pose, engine/beach_dress.h)
    { glm::vec3 sp(0.0f); const bool there = beach_sound_place(sp) && globe::current().home; const double ses = net_ && net_->role() != net::Role::Off && net_->clock_known() ? net_->session_ms() * 0.001 : -1.0;
      beach_music_tick(world_sound_.get(), there, sp, player_.eye_position(), npc_hours, npc_fair, ses, dt); beach_party_tick(dt); }      // (the bar's music: places/beach_music.cpp)
    if (static const bool lg_beach = std::getenv("VIBE_LOG_BEACH") != nullptr; lg_beach && frame_number_ % 120 == 0) {
        const npc::World::BeachCount bc = npc_->beach_count();
        log::infof("[beach] %.2f h, fair %.2f: %d on the beach (%d sitting), %d on the way home, %d at home; %d of their cars in the world (%d driving)", npc_hours, npc_fair, bc.here, bc.sitting, bc.leaving, bc.away, bc.cars, bc.cars_driving);
        {   // (THE EVENING: the track, its beat, and what the bar's people do - dancing, at the counter, under the thatch, at the fires)
            const BeachPartyNow& P = beach_party_now();
            int dance = 0, talk = 0, look = 0, sit = 0, walk = 0, cups = 0, all = 0;
            glm::vec3 sp(0.0f); beach_sound_place(sp);
            for (const npc::View& v : npc_views_) {
                if (v.hidden || v.kind != npc::Kind::Person || npc::dress_of(v.look) != npc::Dress::Beach || glm::distance(v.pos, sp) > 34.0f) continue;
                ++all; if (v.item & 15) ++cups;
                if (v.pose == npc::Pose::Sit) ++sit; else if (v.pose == npc::Pose::Walk) ++walk; else if (v.style == 13) ++dance; else if (v.style == 6) ++talk; else ++look;
            }
            log::infof("[beach] party %.2f h: %s%s%s, beat %.1f at %.1f bpm, level %.2f, energy %.2f; at the bar %d: %d dancing, %d talking, %d standing, %d sitting, %d walking; %d with a glass", npc_hours,
                       beachparty::slot_name(P.slot), P.title[0] ? " - " : "", P.title, P.beat.beats, double(P.beat.bpm), double(P.level), double(P.energy), all, dance, talk, look, sit, walk, cups);
        }
        // (... and who is on the quarter's terrace - the car park, the street: every person and car there, what it does)
        const float ty = places::home().origin("shoreside", glm::vec3(resi::kOriginX, resi::kOriginY, resi::kOriginZ)).y;
        for (const npc::View& v : npc_views_)
            if (!v.hidden && std::abs(v.pos.y - ty) < 1.5f && v.pos.x > resi::kBox[0] - 20.0f && v.pos.x < resi::kBox[2] && v.pos.z < resi::kBox[1] + 40.0f && (npc::dress_of(v.look) == npc::Dress::Beach || v.kind == npc::Kind::Car))
                log::infof("[beach]   %s %d at %.1f %.1f: pose %d style %d act %d speed %.1f yaw %.2f", v.kind == npc::Kind::Car ? "car" : "person", int(v.id), v.pos.x, v.pos.z, int(v.pose), int(v.style), int(v.act), v.speed, v.yaw);
    }
    // (the server module steps it - server::Server::step_npc; a client's only moves its clock)
    // VIBE_NPC_BRAIN=0: the brain (npc/brain.h) switched off - every agent in full detail every step, as before it
    // (the "before" of a before/after: VIBE_LOG_NPC_COST).
    if (static const bool brain_off = std::getenv("VIBE_NPC_BRAIN") && std::atoi(std::getenv("VIBE_NPC_BRAIN")) == 0; brain_off) npc_->brain().set_on(false);
    { CPU_SCOPE("+npc-sim"); srv().attach(npc_.get()); srv().set_time_of_day(npc_hours); srv().step_npc(dt * kFast); }
    // VIBE_LOG_COMMUTE=1: the commuters' routes as they are planned, cars stuck, and every 600 frames a census
    if (static const bool lc = std::getenv("VIBE_LOG_COMMUTE") != nullptr; !npc_->replica()) {
        const std::string cl = npc_->commute_log();       // (taken every frame, logged or not)
        if (lc) {
            std::istringstream ls(cl);
            for (std::string line; std::getline(ls, line);) log::infof("%s", line.c_str());
            if (frame_number_ % 600 == 0) {
                log::infof("%s", npc_->commute_census().c_str());
                // (the models lent: to cars that move, to cars that stand - jeep.cpp npc_cars_place - and how many cars stand within 700 m)
                int lent[2] = { 0, 0 }, pool[2] = { 0, 0 }, stand = 0;
                for (const NpcCar& c : npc_cars_) { ++pool[c.still ? 1 : 0]; if (c.agent >= 0) ++lent[c.still ? 1 : 0]; }
                for (const npc::View& v : npc_views_) if (v.kind == npc::Kind::Car && !v.hidden && v.pose == npc::Pose::Park && glm::distance(v.pos, player_.eye_position()) < 700.0f) ++stand;
                log::infof("[commute] car models lent: %d of %d to cars that move, %d of %d to cars that stand; %d cars stand within 700 m", lent[0], pool[0], lent[1], pool[1], stand);
            }
        }
    }
    cost_step += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_step).count();
    npc_->views(npc_views_);
    { CPU_SCOPE("+npc-feet");
    npc_feet_on_ground_impl(npc_views_, dt, player_.eye_position(), physics_.get(), [this](float x, float z) { return people_ground(x, z); },
                            [this](float x, float z, float stand, float ed) {      // (the land as drawn from close by: vk_engine/ground_close.h)
                                return ground_close(x, z, stand, sample_terrain_height(x, z), rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24), ed);
                            }); }
    for (float& t : npc_nodriver_) t = std::max(0.0f, t - dt);
    // (shot or taken a moment ago, and this copy of the host's world has not heard yet)
    for (size_t i = 0; i < npc_views_.size() && i < size_t(npc::kMaxViews); ++i) {
        if (npc_gone_[i] <= 0.0f) continue;
        npc_gone_[i] -= dt;
        npc::View& v = npc_views_[i];
        v.hidden = true; v.car = npc::kNoCar; v.pos.y -= 20000.0f;
    }
    { CPU_SCOPE("+npc-crowd"); npc_crowd_show(dt); }
    // THE AMBULANCES (medic_world.cpp, npc/medic.h): stepped as fast as the NPC world, their cars and
    // paramedics after its views (from npc::kMaxViews on), their stretchers
    { CPU_SCOPE("+npc-medic"); medic_tick(dt, kFast); }
    medic_views(npc_views_);
    medic_place_stretchers();
    // THE QUARRY'S LORRIES (quarry.cpp, npc/quarry.h): the same way, after the ambulances' views
    { CPU_SCOPE("+npc-quarry"); quarry_tick(dt, kFast); }
    vspace_check();                        // (VIBE_LOG_OVERLAP: vehicles whose outlines overlap - vehicle_space_world.cpp)
    quarry_views(npc_views_);
    // THE ROAD WORKS' TEAMS (works_world.cpp, npc/works.h): after the lorries' views
    { CPU_SCOPE("+npc-works"); works_tick(dt, kFast); }
    works_views(npc_views_);
    minigame_views(npc_views_);            // (the race's drivers and pit crew: places/race_game.cpp)
    story_people_views(npc_views_);       // (a story scene's seated passengers: story/story.cpp)
    quarry_place_loads();
    works_place();
    road_fit_log(npc_views_);      // (VIBE_LOG_ROADFIT: medic_world.cpp)
    views_overlap_check(npc_views_, player_.eye_position());      // (VIBE_LOG_OVERLAP_DRAWN: vehicle_space_world.cpp)
    { CPU_SCOPE("+npc-cars"); npc_cars_place(npc_views_, dt); }
    { CPU_SCOPE("+npc-hits"); npc::cost::Scope cs_(npc::cost::Hits); car_hits_tick(dt); }                     // (cars that strike people: car_hits.cpp)
    // VIBE_LOG_NPC_SMOOTH=1: how evenly the NPC cars' drawn bodies move (2026-12-01, "the ambulances and the
    // lorries move in steps"): per shown car that drives, the drawn speed (the body's ground-plan move over the
    // VIBE_LOG_PILE=1 (2026-12-04, "a car parked with dozens of people inside"): every 5 s, every car of the
    // views that has more than one person in a seat, or three or more people standing within its outline.
    if (static const bool lp = std::getenv("VIBE_LOG_PILE") != nullptr; lp && frame_number_ % 300 == 0) {
        for (size_t i = 0; i < npc_views_.size(); ++i) {
            const npc::View& c = npc_views_[i];
            if (c.kind != npc::Kind::Car || c.hidden) continue;
            int seat[4] = { 0, 0, 0, 0 }, on = 0;
            for (const npc::View& p : npc_views_) {
                if (p.kind != npc::Kind::Person) continue;
                if (p.hidden) { if (p.car == i) ++seat[p.seat & 3]; }
                else if (glm::distance(glm::vec2(p.pos.x, p.pos.z), glm::vec2(c.pos.x, c.pos.z)) < 1.6f && std::abs(p.pos.y - c.pos.y) < 3.0f) ++on;
            }
            if (seat[0] > 1 || seat[1] > 1 || seat[2] > 1 || on >= 3)
                log::infof("[pile] car %d (look %d, pose %d) at %.0f %.0f %.0f: seats %d %d %d, %d on foot inside its outline", int(i), int(c.look), int(c.pose), c.pos.x, c.pos.y, c.pos.z, seat[0], seat[1], seat[2], on);
        }
    }
    // VIBE_LOG_STUCK=1 (2026-12-04, "cars stuck inside the exit ramp at the big interchange"): every NPC car shown
    // that (a) has stood for 40 s (said every 30 s while it stands: where, on which road, how far its height is
    // from the road's surface there), or (b) moves on a ramp or a road more than 0.5 m over or under its surface.
    if (static const bool ls = std::getenv("VIBE_LOG_STUCK") != nullptr; ls && highway::ready()) {
        struct St { float stand = 0.0f, said = 0.0f, off_said = 0.0f; glm::vec3 at{0.0f}; };
        static std::vector<St> st;
        if (st.size() < npc_views_.size()) st.resize(npc_views_.size());
        for (size_t i = 0; i < npc_views_.size(); ++i) {
            const npc::View& c = npc_views_[i];
            St& S = st[i];
            if (c.kind != npc::Kind::Car || c.hidden) { S = St{}; continue; }
            const bool still = glm::distance(S.at, c.pos) < 0.6f;
            if (!still) { S.at = c.pos; S.stand = 0.0f; S.said = 0.0f; } else S.stand += dt;
            float rh = 0.0f, d = 0.0f, h = 0.0f, sm = 0.0f; int line = -1;
            const bool ramp = highway::ramp_at(c.pos.x, c.pos.z, 1.0f, rh);
            const bool road = highway::nearest(c.pos.x, c.pos.z, 30.0f, d, h, sm, line);
            const int on = highway::on_line(c.pos.x, c.pos.z, c.pos.y);
            // (the surface it should be on: the ramp's when that is the nearer in height, else the road's)
            float surf = road ? h : c.pos.y;
            if (ramp && (!road || std::abs(rh - c.pos.y) < std::abs(surf - c.pos.y))) surf = rh;
            const float off = c.pos.y - surf;
            S.off_said = std::max(0.0f, S.off_said - dt);
            if (!still && (ramp || (road && std::abs(d) < 5.5f)) && std::abs(off) > 0.5f && S.off_said <= 0.0f) {
                S.off_said = 5.0f;
                log::infof("[stuck] car %d (look %d, style %d) MOVES %.1f m/s at %.1f %.2f %.1f: %+.2f m off the surface (ramp %d at %.2f, road line %d at %.2f, %.1f m from its middle, on_line %d)", int(i), int(c.look), int(c.style), double(c.speed), c.pos.x, c.pos.y, c.pos.z, double(off), int(ramp), double(rh), line, double(h), double(d), on);
            }
            if (S.stand >= 40.0f && S.stand - S.said >= 30.0f) {
                S.said = S.stand;
                int riders = 0;
                for (const npc::View& p : npc_views_) if (p.kind == npc::Kind::Person && p.hidden && p.car == i) ++riders;
                log::infof("[stuck] car %d (look %d, style %d, %d inside) STANDS %.0f s at %.1f %.2f %.1f yaw %.2f: %+.2f m off the surface (ramp %d at %.2f, road line %d at %.2f, %.1f m from its middle, on_line %d)", int(i), int(c.look), int(c.style), riders, double(S.stand), c.pos.x, c.pos.y, c.pos.z, double(c.yaw), double(off), int(ramp), double(rh), line, double(h), double(d), on);
            }
        }
    }
    road_fit_log(npc_views_);      // (VIBE_LOG_ROADFIT: medic_world.cpp)
    { CPU_SCOPE("+npc-cars"); npc_cars_place(npc_views_, dt); }
    // VIBE_LOG_NPC_SMOOTH=1: how evenly the NPC cars' drawn bodies move (2026-12-01, "the ambulances and the
    // lorries move in steps"): per shown car that drives, the drawn speed (the body's ground-plan move over the
    // frame's dt) over 120 frames - its mean, spread (std / mean) and least and most; a car in steps has a
    // spread near 1 or more and frames that do not move at all.
    if (static const bool ls = std::getenv("VIBE_LOG_NPC_SMOOTH") != nullptr; ls && dt > 1e-4f) {
        struct Acc { int agent = -1; glm::vec2 last{0.0f}; double s = 0.0, ss = 0.0; float lo = 1e9f, hi = 0.0f; int n = 0; };
        static std::vector<Acc> acc;
        acc.resize(npc_cars_.size());
        for (size_t k = 0; k < npc_cars_.size(); ++k) {
            const NpcCar& c = npc_cars_[k]; Acc& A = acc[k];
            const glm::vec2 p(c.last.x, c.last.z);          // (where npc_cars_place put the body this frame: its view's place)
            const bool drives = c.agent >= 0 && size_t(c.agent) < npc_views_.size() && npc_views_[size_t(c.agent)].pose == npc::Pose::Drive && std::abs(npc_views_[size_t(c.agent)].speed) > 2.0f;
            if (c.agent != A.agent || !drives) { A = Acc(); A.agent = drives ? c.agent : -1; A.last = p; continue; }
            const float v = glm::distance(p, A.last) / dt;
            A.last = p; A.s += v; A.ss += double(v) * v; A.lo = std::min(A.lo, v); A.hi = std::max(A.hi, v); ++A.n;
        }
        if (frame_number_ % 120 == 0) {
            for (size_t k = 0; k < acc.size(); ++k) {
                Acc& A = acc[k];
                if (A.n < 30) continue;
                const npc::View& v = npc_views_[size_t(A.agent)];
                const double m = A.s / A.n, sd = std::sqrt(std::max(0.0, A.ss / A.n - m * m));
                const int kind = npc::car_kind(v.look);
                log::infof("[npc-smooth] car %d (%s) at %.0f m: drawn speed mean %.2f m/s, spread %.3f, least %.2f, most %.2f over %d frames (its speed %.1f)", A.agent,
                           kind == npc::kAmbulance ? "ambulance" : kind == npc::kTipper ? "tipper" : (v.style & npc::kCarBus) ? "bus" : "car",
                           double(glm::distance(v.pos, player_.eye_position())), m, m > 1e-3 ? sd / m : 0.0, double(A.lo), double(A.hi), A.n, double(v.speed));
                const int agent = A.agent; A = Acc(); A.agent = agent; A.last = glm::vec2(npc_cars_[k].last.x, npc_cars_[k].last.z);
            }
        }
    }
    police_place(dt);                          // (the police cars' light bars and sirens; VIBE_LOG_TRAFFIC - jeep.cpp)
    {
        const auto t_pose = std::chrono::steady_clock::now();
        { CPU_SCOPE("+npc-pose"); npc_pose(dt); }
        cost_pose += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_pose).count();
    }
    npc_dying_pose(dt);                    // (blood_update: frame.cpp, every frame whatever the NPC world does)
    // VIBE_LOG_NPC_FLOAT=1 (2026-11-30; 2026-12-04 rewritten after "i still see sometimes people floating a bit above
    // the ground. like 10 or 20 cm"): every 300 frames, for everybody shown who stands or walks, the height of the
    // feet (where the body is placed) over WHAT IS DRAWN UNDER THEM - the higher of the ground as drawn from close by
    // (ground_drawn: every octave and the close relief) and the top of a solid thing within a step of the feet (a
    // slab, a pavement, a floor: a ray down through the physics world). A line each for those more than 4 cm off,
    // naming the class: `land` (on the terrain) or `floor` (on something built), `home` (inside the home tile) or
    // `away`; then the count and the worst of each class.
    // =walk (2026-12-10, "NPCs sometimes walk inside the ground"): instead, EVERY frame, everybody who walks within 60 m of
    // the eye; every 600 frames one line - how many looks, the mean distance of the feet from what is under them, the
    // lowest and the highest - and from the start. VIBE_NO_PATH_FLOOR=1 walks the navmesh paths as before, to compare.
    struct WalkOff { long n = 0; double sum = 0.0; float lo = 0.0f, hi = 0.0f; };
    static WalkOff wk, wk_all;
    static const bool walk_only = [] { const char* e = std::getenv("VIBE_LOG_NPC_FLOAT"); return e && std::string(e) == "walk"; }();
    if (walk_only && frame_number_ % 600 == 599 && wk.n) {
        wk_all.n += wk.n; wk_all.sum += wk.sum; wk_all.lo = std::min(wk_all.lo, wk.lo); wk_all.hi = std::max(wk_all.hi, wk.hi);
        log::infof("[npc-float] walkers within 60 m: %ld looks, mean %.3f m off, lowest %+.3f, highest %+.3f; since the start %ld looks, mean %.3f, lowest %+.3f, highest %+.3f",
                   wk.n, wk.sum / double(wk.n), double(wk.lo), double(wk.hi), wk_all.n, wk_all.sum / double(wk_all.n), double(wk_all.lo), double(wk_all.hi));
        wk = WalkOff{};
    }
    if (static const bool lf = std::getenv("VIBE_LOG_NPC_FLOAT") != nullptr; lf && (walk_only || frame_number_ % 300 == 0)) {
        const auto ground_drawn = [&](float x, float z) { const float h = sample_terrain_height(x, z); return h + std::max(0.0f, raymarch_ground_relief(x, z, h, rt_.water_level)); };
        struct Cls { int n = 0, off = 0; float lo = 0.0f, hi = 0.0f; };
        Cls cls[4];
        const char* cname[4] = { "land home", "land away", "floor home", "floor away" };
        for (size_t i = 0; i < npc_views_.size(); ++i) {
            const npc::View& v = npc_views_[i];
            if (v.kind != npc::Kind::Person || v.hidden || (v.pose != npc::Pose::Walk && v.pose != npc::Pose::Stand)) continue;
            if (glm::distance(v.pos, player_.eye_position()) > 120.0f) continue;
            const float drawn = people_ground(v.pos.x, v.pos.z), relief = ground_drawn(v.pos.x, v.pos.z) - sample_terrain_height(v.pos.x, v.pos.z);      // (what people stand on - the land WITHOUT its close relief, as the player, and the paved places; the relief drawn over it is named apart)
            float floor_y = -1e9f;
            if (physics_) {
                const PhysicsWorld::RayHit h = physics_->raycast(v.pos + glm::vec3(0.0f, 0.45f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 1.2f);
                if (h.hit && h.distance > 0.03f && !h.dynamic) floor_y = h.position.y;
            }
            const bool on_floor = floor_y > drawn + 0.03f && (!walk_only || floor_y - v.pos.y <= npc::kStepUp);      // (=walk: furniture he brushes - a sunbed's end, 0.43 m - is not his floor)
            // (2026-12-04, second round: on open land, against the land AS DRAWN from close by under the middle of
            //  the body - ground_close.h; the feet rest on the mean under the footprint, so single stones show here)
            const float ed = glm::distance(v.pos, player_.eye_position());
            const float seen = ground_close(v.pos.x, v.pos.z, drawn, sample_terrain_height(v.pos.x, v.pos.z), rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24), ed);
            const float under = on_floor ? floor_y : (seen > kGroundNotLand * 0.5f && ed < 60.0f ? seen : drawn), d = v.pos.y - under;
            const bool home = std::abs(v.pos.x) < 1022.0f && std::abs(v.pos.z) < 1022.0f;
            if (walk_only) {
                if (v.pose == npc::Pose::Walk && ed < 60.0f) {
                    ++wk.n; wk.sum += std::abs(d); wk.lo = std::min(wk.lo, d); wk.hi = std::max(wk.hi, d);
                    if (std::abs(d) > 0.10f && frame_number_ % 15 == 0)
                        log::infof("[npc-float] walker %zu at (%.2f, %.3f, %.2f) %+.3f m: people_ground %.3f, solid top %.3f, close land %.3f, terrain %.3f, formula %.3f; %s", i, v.pos.x, v.pos.y, v.pos.z, double(d),
                                   double(drawn), double(floor_y), double(seen), double(sample_terrain_height(v.pos.x, v.pos.z)), double(world_ground_height(v.pos.x, v.pos.z, rt_.water_level, 9)), npc_ ? npc_->walk_state(int(i)).c_str() : "");
                }
                continue;
            }
            Cls& c = cls[(on_floor ? 2 : 0) + (home ? 0 : 1)];
            ++c.n; c.lo = std::min(c.lo, d); c.hi = std::max(c.hi, d);
            if (std::abs(d) > 0.04f) {
                ++c.off;
                log::infof("[npc-float] person %zu (%s, pose %d style %d) at (%.1f, %.3f, %.1f): feet %+.3f m over what is under them (ground people stand on %.3f, solid top %.3f, close relief drawn there %.3f, 9-octave land %.3f)",
                           i, cname[(on_floor ? 2 : 0) + (home ? 0 : 1)], int(v.pose), int(v.style), v.pos.x, v.pos.y, v.pos.z, double(d), double(drawn), double(floor_y > -1e8f ? floor_y : 0.0f),
                           double(relief), double(world_ground_height(v.pos.x, v.pos.z, rt_.water_level, 9)));
            }
        }
        for (int k = 0; k < 4; ++k)
            if (cls[k].n) log::infof("[npc-float] %s: %d of %d more than 4 cm off; lowest %+.3f, highest %+.3f m", cname[k], cls[k].off, cls[k].n, double(cls[k].lo), double(cls[k].hi));
    }
    // VIBE_TEST_NPC_KILL=<frame>[,<skip>]: at that frame the six people nearest the eye that have a
    // body are shot from where the eye is (after the <skip> nearest) - tests of how they fall.
    if (static const char* tk = std::getenv("VIBE_TEST_NPC_KILL"); tk) {
        int at = 0, skip = 0; std::sscanf(tk, "%d,%d", &at, &skip);
        if (int(frame_number_) == at) {
            std::vector<std::pair<float, int>> who;
            for (const MpAvatar& a : npc_bodies_) if (a.present && a.id >= 1 && a.id <= uint32_t(npc::kMaxViews) && a.id <= npc_views_.size() && !npc_views_[a.id - 1].hidden) who.push_back({ glm::distance(a.eye, current_frame_view_.eye_pos), int(a.id) - 1 });
            std::sort(who.begin(), who.end());
            for (size_t i = size_t(skip); i < who.size() && i < size_t(skip) + 6; ++i) {
                const npc::View& v = npc_views_[size_t(who[i].second)];
                const glm::vec3 chest = v.pos + glm::vec3(0.0f, v.pose == npc::Pose::Sit ? 0.45f : 1.25f, 0.0f);
                log::infof("[npc] test: person %d (pose %d style %d, speed %.1f) at %.1f m", who[i].second, int(v.pose), int(v.style), v.speed, double(who[i].first));
                npc_hit(who[i].second, chest, glm::normalize(chest - current_frame_view_.eye_pos));
            }
        }
    }
    // VIBE_SHOT_FRAMES=<f>,<f>,...: a picture at each of those frames besides the --screenshot one - <shot>_f<f>.png (a fall,
    // frame by frame, in one run)
    if (static const char* sf = std::getenv("VIBE_SHOT_FRAMES"); sf && !opts_.screenshot_path.empty()) {
        for (const char* q = sf; q && *q; q = std::strchr(q, ','), q = q ? q + 1 : q)
            if (std::atoi(q) == int(frame_number_)) {
                const std::string& p = opts_.screenshot_path;
                const size_t dot = p.rfind('.');
                pending_screenshot_path_ = p.substr(0, dot) + "_f" + std::to_string(frame_number_) + (dot == std::string::npos ? std::string(".png") : p.substr(dot));
            }
    }
    // VIBE_TEST_CAR_KILL=<frame>: at that frame the car being driven nearest the eye is wrecked where it
    // is - tests of how the others get past it (npc/commute.cpp PASSING WHAT STANDS FOR GOOD).
    if (static const int ck = std::getenv("VIBE_TEST_CAR_KILL") ? std::atoi(std::getenv("VIBE_TEST_CAR_KILL")) : -1; ck >= 0 && int(frame_number_) == ck && npc_ && !npc_->replica()) {
        int best = -1; float bd = 1e9f;
        for (size_t i = 0; i < npc_views_.size(); ++i) {
            const npc::View& v = npc_views_[i];
            if (v.kind != npc::Kind::Car || v.hidden || v.pose != npc::Pose::Drive) continue;
            const float d = glm::distance(v.pos, current_frame_view_.eye_pos);
            if (d < bd) { bd = d; best = int(i); }
        }
        if (best >= 0) { const bool ok = npc_->kill(best); log::infof("[npc] test: car %d at (%.0f, %.0f), %.0f m off, wrecked: %s", best, npc_views_[size_t(best)].pos.x, npc_views_[size_t(best)].pos.z, double(bd), ok ? "yes" : "no"); }
    }
    // VIBE_NPC_CAM=<who>[,<metres>[,<degrees>[,<height>]]]: the eye is put beside somebody and
    // stays with them (tests and captures; use it with VIBE_TEST_HOLD). <who>: bar, table (eat,
    // talk), counter, bartender, look, walk or walk<0..7> (the way of walking), run, driver (a car that
    // drives), car<k> (a driving car of kind k, npc/car_kinds.h), mh<k> (somebody on foot drawn as the cast's identity k), bus (the shuttle bus), desk, point, group, watch, tech (the pavilion's and the pad's people), id<n>
    // (w-<who>: a woman who fits - the builds' captures, player_body.cpp people_look.) The
    // nearest to where the game started that fits. <degrees>: 0 looks them
    // in the face, 90 from their right side, 180 from behind; <height> above their feet.
    // A fifth number, <aim>: the height over the feet the eye looks at (default 1.05, sitting
    // 0.95; 1.6 for a face close up).
    // VIBE_NPC_CAM_AT=<frame>:<spec>;<frame>:<spec>..: from each frame the eye is with that VIBE_NPC_CAM spec (several people
    // in one run: a guard, then an officer ...; 2026-12-10, agent "cops")
    static std::string cam_spec;
    const char* nc = std::getenv("VIBE_NPC_CAM");
    bool spec_changed = false;
    if (static const char* at = std::getenv("VIBE_NPC_CAM_AT"); at) {      // VIBE_NPC_CAM_AT=<frame>:<spec>;<frame>:<spec>..: VIBE_NPC_CAM specs by frame (several people in one run)
        std::string cur; std::stringstream ss(at); std::string t;
        while (std::getline(ss, t, ';')) { const size_t c = t.find(':'); if (c != std::string::npos && int(frame_number_) >= std::atoi(t.c_str())) cur = t.substr(c + 1); }
        if (cur != cam_spec) { cam_spec = cur; spec_changed = true; }
        nc = cam_spec.empty() ? nc : cam_spec.c_str();
    }
    if (nc) {
        char who[32] = { 0 }; float dist = 3.0f, ang = 35.0f, up = 1.45f, aim = -1.0f;
        std::sscanf(nc, "%31[^,],%f,%f,%f,%f", who, &dist, &ang, &up, &aim);
        // VIBE_NPC_CAM_MOVE=<degrees a second>,<metres a second>,<from frame>[,<metres a second up>]: from that
        // frame the eye goes round them, comes closer (negative) or backs off, rises (captures)
        if (static const char* mv = std::getenv("VIBE_NPC_CAM_MOVE"); mv) {      // VIBE_NPC_CAM_MOVE=<deg/s>,<m/s>,<from frame>[,<m/s up>]: the VIBE_NPC_CAM eye moves (captures)
            float da = 0.0f, dd = 0.0f, from = 0.0f, du = 0.0f;
            std::sscanf(mv, "%f,%f,%f,%f", &da, &dd, &from, &du);
            const float t = std::max(float(frame_number_) - from, 0.0f) / 60.0f;
            ang += da * t; dist = std::max(dist + dd * t, 0.4f); up += du * t;
        }
        const bool woman = std::strncmp(who, "w-", 2) == 0;
        const bool heavy = std::strncmp(who, "h-", 2) == 0;      // (h-<who>: a man of the heavy build - the limb guard's captures)
        const std::string w(woman || heavy ? who + 2 : who);
        static int held = -1;
        if (spec_changed) held = -1;
        auto fits = [&](const npc::View& v) {
            if (woman && (v.kind != npc::Kind::Person || !people_look(((uint32_t(v.id)) << 8 | uint32_t(v.look)) + 1u, uint8_t(npc::dress_of(v.look))).female)) return false;
            if (heavy && (v.kind != npc::Kind::Person || people_body_build(((uint32_t(v.id)) << 8 | uint32_t(v.look)) + 1u, uint8_t(npc::dress_of(v.look))) != 2)) return false;
            if (v.kind == npc::Kind::Car && w == "bus") return (v.style & npc::kCarBus) != 0 && !v.hidden;     // (the shuttle bus, moving or at a stop)
            // (the car the eye is with stays the one, also once its driver was shot and it rolls to a stop)
            if (v.kind == npc::Kind::Car && w == "driver" && held >= 0 && size_t(held) < npc_views_.size() && &v == &npc_views_[size_t(held)]) return !v.hidden;
            if (v.kind == npc::Kind::Car) return v.pose == npc::Pose::Drive && std::abs(v.speed) > 3.0f && (w == "driver" || (w.rfind("car", 0) == 0 && w.size() > 3 && npc::car_kind(v.look) == std::atoi(w.c_str() + 3)) || (w == "police" && (v.style & npc::kCarPolice)) || (w == "passing" && (v.style & npc::kCarOvertaking)));
            if (v.hidden) return false;
            if (w.rfind("id", 0) == 0) return int(v.id) == std::atoi(w.c_str() + 2);
            // (mh<k>: somebody on foot drawn as the cast's identity k - assets/people_mh/cast.txt; 2026-12-10, agent "shoulder")
            if (w.size() > 2 && w.rfind("mh", 0) == 0 && std::isdigit(static_cast<unsigned char>(w[2])))
                return v.kind == npc::Kind::Person && v.car == npc::kNoCar && v.pose != npc::Pose::Sit && people_look(((uint32_t(v.id)) << 8 | uint32_t(v.look)) + 1u, uint8_t(npc::dress_of(v.look))).mh == std::atoi(w.c_str() + 2);
            if (w == "bartender") return v.kind == npc::Kind::Person && (v.pose == npc::Pose::Stand || v.pose == npc::Pose::Work) && v.style == 12;    // (the beach bar's: face close-ups, VIBE_FACE_CAM)
            if (v.act != npc::Act::None) return false;
            if (w == "bar") return v.pose == npc::Pose::Sit && v.style == 1;
            if (w == "table") return v.pose == npc::Pose::Sit && (v.style == 2 || v.style == 3);
            if (w == "eat") return v.pose == npc::Pose::Sit && v.style == 2;
            if (w == "talk") return v.pose == npc::Pose::Sit && v.style == 3;
            if (w == "counter") return v.pose == npc::Pose::Work && v.style == 1;
            if (w == "look") return v.pose == npc::Pose::Stand && v.style > 0 && v.style < 5;
            if (w == "desk") return v.pose == npc::Pose::Sit && v.style == 4;
            if (w == "sunbed") return v.pose == npc::Pose::Sit && v.style == 5;        // (lying on a sunbed / on a towel: the beach)
            if (w == "towel") return v.pose == npc::Pose::Sit && v.style == 6;
            if (w == "point") return v.pose == npc::Pose::Stand && v.style == 5;
            if (w == "group") return v.pose == npc::Pose::Stand && v.style == 6;
            if (w == "dance") return v.pose == npc::Pose::Stand && v.style == 13;      // (the beach bar's dance floor)
            if (w == "group2" && v.pose == npc::Pose::Stand && v.style == 6) {      // (one of a group: another stands within reach - the bar's groups)
                int near_ones = 0;
                for (const npc::View& o : npc_views_) if (&o != &v && o.kind == npc::Kind::Person && !o.hidden && o.pose == npc::Pose::Stand && o.style == 6 && glm::distance(o.pos, v.pos) < barcrowd::kGroupReach) ++near_ones;
                return near_ones >= 2;
            }
            if (w == "watch") return v.pose == npc::Pose::Stand && v.style == 7;
            if (w == "tech") return v.pose == npc::Pose::Work && v.style == 0 && v.car == npc::kNoCar && glm::distance(v.pos, launch_pad_) < 120.0f;
            if (w == "wait") return v.pose == npc::Pose::Stand && v.style == 0;          // (at a bus stop)
            if (w == "run") return v.pose == npc::Pose::Run;
            if (w == "homeward") return v.kind == npc::Kind::Person && !v.hidden && v.pose == npc::Pose::Walk && v.id < npc::kMaxViews && g_bd_look[v.id] >= 0 && g_bd_state[v.id].street;      // (a beach day guest on the way home in street clothes: engine/beach_dress.h)
            if (w == "guard") return v.style == npc::kStyleGuard && npc::dress_of(v.look) == npc::Dress::Soldier && v.car == npc::kNoCar;      // (a guard at his post: ARMED GUARDS)
            if (w == "officer") return npc::is_police(v.look) && v.car == npc::kNoCar && v.pose != npc::Pose::Sit;      // (a police officer on foot)
            if (w == "armed") return npc::armed::armed_now(v);
            if (w.rfind("walk", 0) == 0) return v.pose == npc::Pose::Walk && std::abs(v.speed) > 0.3f && (w.size() == 4 || int(v.look % 8) == std::atoi(w.c_str() + 4));
            return false;
        };
        // VIBE_NPC_CAM_STAY=1: once that person is gone (shot: VIBE_TEST_NPC_KILL) the eye stays where it was - no jump to another
        static bool had_one = false;
        static const bool cam_stay = std::getenv("VIBE_NPC_CAM_STAY") != nullptr;
        if (cam_stay && had_one && (held < 0 || size_t(held) >= npc_views_.size() || !fits(npc_views_[size_t(held)]))) held = -1;
        else if (held < 0 || size_t(held) >= npc_views_.size() || !fits(npc_views_[size_t(held)])) {
            held = -1; float bd = 1e18f;
            for (size_t i = 0; i < npc_views_.size(); ++i) {
                if (!fits(npc_views_[i])) continue;
                const float d = glm::distance(npc_views_[i].pos, player_.position);
                if (d < bd) { bd = d; held = int(i); }
            }
            if (held >= 0) {
                const npc::View& v = npc_views_[size_t(held)];
                log::infof("[npc] the eye goes to %s %d (id %d, pose %d style %d look %d) at (%.1f, %.1f, %.1f) yaw %.2f", v.kind == npc::Kind::Car ? "car" : "person", held, int(v.id), int(v.pose), int(v.style), int(v.look), v.pos.x, v.pos.y, v.pos.z, v.yaw);
            }
        }
        if (held >= 0) {
            had_one = true;
            const npc::View& v = npc_views_[size_t(held)];
            const bool sits = v.kind == npc::Kind::Person && v.pose == npc::Pose::Sit;
            glm::vec3 feet = v.pos;
            if (sits) feet.y -= float(npc::kSeatHeightCm[v.style == 1 ? 1 : 0]) * 0.01f;
            const float a = v.yaw + glm::radians(ang);
            glm::vec3 eye = feet + glm::vec3(std::sin(a) * dist, up, -std::cos(a) * dist);
            glm::vec3 d = glm::normalize(feet + glm::vec3(0.0f, aim > 0.0f ? aim : (sits ? 0.95f : 1.05f), 0.0f) - eye);
            // VIBE_FACE_CAM=<metres>[,<degrees>[,<up>]] (with VIBE_NPC_CAM choosing who): the eye in front of that person's FACE as it
            // is drawn - from the head's pose, not the agent's yaw - looking at the point between the eyes and the mouth; no
            // collision (fly mode). <degrees>: round the head, + to the person's left; <up>: metres above that point. Face close-ups.
            if (static const char* fc = std::getenv("VIBE_FACE_CAM"); fc && v.kind == npc::Kind::Person) {      // VIBE_FACE_CAM=<m>[,<deg>[,<up>]]: with VIBE_NPC_CAM, the eye face-on before that person's face, no collision
                float fd = 0.6f, fa = 0.0f, fu = 0.0f;
                std::sscanf(fc, "%f,%f,%f", &fd, &fa, &fu);
                if (static const char* ft = std::getenv("VIBE_FACE_CAM_TURN"); ft) {      // VIBE_FACE_CAM_TURN=<deg>,<frames>[,<from frame>]: the face cam steps that far round the head every <frames> frames (one run, every side: the hair sheets)
                    float step = 90.0f; int every = 300, from = 0;
                    std::sscanf(ft, "%f,%d,%d", &step, &every, &from);
                    fa += step * float(std::max(int(frame_number_) - from, 0) / std::max(every, 1));
                }
                const int hb = body_bone("Head"), el = body_bone("LeftEye"), er = body_bone("RightEye");
                bool face_found = false;
                for (const MpAvatar& av : npc_bodies_) {
                    if (av.id != uint32_t(v.id) + 1u || av.pose_rows.size() < body_bones_.size() * 3 || hb < 0 || el < 0 || er < 0) continue;
                    const PersonLook lk = people_look(av.person, av.dress);
                    const glm::mat4 M = av.model * glm::scale(glm::mat4(1.0f), glm::vec3(lk.width, lk.height, lk.width));
                    // (the rows carry THIS BODY's rest pose - a build's own joints, as talk.cpp talk_head_of: 2026-12-09, a MetaHuman's
                    //  eyes were taken from the soldier's rest joints)
                    const bool built = av.build > 0 && av.build < kPeopleBuilds && people_ && people_->build_joints[av.build].size() > size_t(std::max({ hb, el, er }));
                    auto rest_of = [&](int bone) { return built ? people_->build_joints[av.build][size_t(bone)] : body_bones_[size_t(bone)].head; };
                    auto posed = [&](int bone, glm::vec3 p) {      // (a rest-pose point carried by a bone's palette rows, then into the world)
                        const glm::vec4* r = &av.pose_rows[size_t(bone) * 3];
                        const glm::vec4 q(p, 1.0f);
                        return glm::vec3(M * glm::vec4(glm::dot(r[0], q), glm::dot(r[1], q), glm::dot(r[2], q), 1.0f));
                    };
                    const glm::vec3 eyes = 0.5f * (posed(el, rest_of(el)) + posed(er, rest_of(er)));
                    const glm::vec3 hp = rest_of(hb);
                    // (the face looks toward -z in the rest pose - cube_skin.vert; its up is +y)
                    // (level: the head's facing on the ground plane - a head bent over the counter put the eye under the chin)
                    glm::vec3 fwd = posed(hb, hp + glm::vec3(0.0f, 0.0f, -0.1f)) - posed(hb, hp);
                    fwd.y = 0.0f;
                    fwd = glm::dot(fwd, fwd) > 1e-8f ? glm::normalize(fwd) : glm::vec3(std::sin(v.yaw), 0.0f, -std::cos(v.yaw));
                    const glm::vec3 upv(0.0f, 1.0f, 0.0f);
                    const glm::vec3 target = eyes - upv * 0.035f;
                    const float ra = glm::radians(fa);
                    const glm::vec3 side = glm::normalize(glm::cross(upv, fwd));          // (the person's left)
                    eye = target + (fwd * std::cos(ra) + side * std::sin(ra)) * fd + glm::vec3(0.0f, fu, 0.0f);
                    d = glm::normalize(target - eye);
                    fly_mode_ = true;
                    face_found = true;
                    if (frame_number_ % 300 == 0) log::infof("[face] face cam on person %u (build %d): face at (%.2f, %.2f, %.2f), %.2f m over its feet, looking (%.2f, %.2f, %.2f)", av.id - 1u, int(av.build), target.x, target.y, target.z, double(target.y - av.model[3].y), fwd.x, fwd.y, fwd.z);      // (every 5 s)
                    break;
                }
                if (!face_found && frame_number_ % 300 == 0) log::warnf("[face] face cam: person %d has no posed body drawn - the eye stays at VIBE_NPC_CAM's", int(v.id));
            }
            player_.position = eye - (player_.eye_position() - player_.position);
            player_.velocity = glm::vec3(0.0f);
            player_.yaw = std::atan2(d.x, -d.z);
            player_.pitch = std::asin(glm::clamp(d.y, -1.0f, 1.0f));
            prev_player_position_ = player_.position;
            globe_moved_player_ = true;                    // (VIBE_TEST_HOLD holds this place now)
        }
    }
    if (static const bool lg = std::getenv("VIBE_LOG_NPC") != nullptr; lg && frame_number_ % 300 == 0) {
        const npc::World::Census c = npc_->census();
        int drawn = 0; for (const MpAvatar& a : npc_bodies_) drawn += a.drawn ? 1 : 0;
        {
            int lent = 0, present = 0, lod3 = 0, nopal = 0; float near_car = 1e9f, near_man = 1e9f;
            for (const NpcCar& c : npc_cars_) lent += c.agent >= 0 ? 1 : 0;
            for (const MpAvatar& a : npc_bodies_) { present += a.present ? 1 : 0; lod3 += (a.present && a.lod >= 3) ? 1 : 0; nopal += (a.present && a.palette < 0) ? 1 : 0; }
            for (const npc::View& v : npc_views_) { const float d = glm::distance(v.pos, current_frame_view_.eye_pos); if (v.kind == npc::Kind::Car) near_car = std::min(near_car, d); else if (!v.hidden) near_man = std::min(near_man, d); }
            for (const npc::View& v : npc_views_) if (v.kind == npc::Kind::Person && !v.hidden && v.pose == npc::Pose::Walk) log::infof("[npc]   walker %d at %.1f %.1f %.1f yaw %.2f speed %.2f", int(v.id), v.pos.x, v.pos.y, v.pos.z, v.yaw, v.speed);
            for (const npc::View& v : npc_views_) if (v.kind == npc::Kind::Person && !v.hidden && v.pose != npc::Pose::Walk) log::infof("[npc]   person %d pose %d style %d at %.1f %.1f %.1f yaw %.2f", int(v.id), int(v.pose), int(v.style), v.pos.x, v.pos.y, v.pos.z, v.yaw);
            for (const npc::View& v : npc_views_) if (v.kind == npc::Kind::Car && v.pose == npc::Pose::Drive && glm::distance(v.pos, current_frame_view_.eye_pos) < 500.0f) log::infof("[npc]   driving car %d at %.1f %.1f %.1f yaw %.2f speed %.1f (frame %llu)", int(v.id), v.pos.x, v.pos.y, v.pos.z, v.yaw, v.speed, static_cast<unsigned long long>(frame_number_));
            { std::istringstream ds(npc_->describe_site()); std::string ln; while (std::getline(ds, ln)) log::infof("[npc]   %s", ln.c_str()); }
            log::infof("[npc] shown: car slots %zu lent %d, nearest car %.0f m; bodies present %d (level 3: %d, no palette: %d), nearest person %.0f m; bones %zu anim %d",
                       npc_cars_.size(), lent, double(near_car), present, lod3, nopal, double(near_man), body_bones_.size(), int(anim_set_.ok()));
        }
        log::infof("[npc] people %d: sitting %d walking %d in cars %d, not there (nobody near their site) %d, drawn %d | cars %d: at the station %d (longest %.0f s)%s",
                   c.people, c.sitting, c.walking, c.hidden, c.asleep, drawn, c.cars, c.cars_at_site, double(c.longest_visit), npc_->replica() ? " - following the host" : "");
        log::infof("[npc] cost: the world's steps %.3f ms a frame, the bodies' poses %.3f ms a frame (%d agents, %d bodies; mean of 300 frames)", cost_step / 300.0, cost_pose / 300.0, npc_->agent_count(), drawn);
        cost_step = cost_pose = 0.0;
    }
}

void VulkanEngine::npc_pose(float dt) {
    for (MpAvatar& a : npc_bodies_) { a.present = false; a.drawn = false; }
    if (npc_views_.empty() || body_bones_.empty() || !anim_set_.ok()) return;
    dt = glm::clamp(dt, 0.0f, 0.1f);
    const glm::vec3 cam = current_frame_view_.eye_pos;
    const float tan_half = current_frame_view_.proj[1][1] != 0.0f ? 1.0f / std::abs(current_frame_view_.proj[1][1]) : 0.7f;

    // ---- who is shown: the nearest people on foot, and those in the cars that are shown - the
    //      driver and whoever sits beside him. A car that drives has a driver: where the engine
    //      has nobody at its wheel (the traffic the other way carries no people of its own),
    //      one is shown all the same.
    struct Who { float d; int view; int car; int seat; uint32_t id; };
    static std::vector<Who> near_;                  // (kept between frames: no allocation per frame)
    static std::vector<uint8_t> has_driver;
    near_.clear();
    has_driver.assign(npc_views_.size(), 0);
    for (size_t i = 0; i < npc_views_.size(); ++i) {
        const npc::View& v = npc_views_[i];
        if (v.kind != npc::Kind::Person) continue;
        if (v.car < npc_views_.size() && v.seat == 0) has_driver[v.car] = 1;
        const float d = glm::distance(v.pos, cam);
        if (!v.hidden) { if (d < kNpcBodyReach) near_.push_back({ d, int(i), -1, 0, uint32_t(v.id) + 1u }); }
        else if (v.car < npc_views_.size() && v.seat < 2 && d < kNpcCarBodyReach) near_.push_back({ d, int(i), int(v.car), int(v.seat), uint32_t(v.id) + 1u });
    }
    for (size_t i = 0; i < npc_views_.size(); ++i) {
        const npc::View& v = npc_views_[i];
        if (v.kind != npc::Kind::Car || has_driver[i] || v.pose != npc::Pose::Drive) continue;
        if (i < size_t(npc::kMaxViews) && npc_nodriver_[i] > 0.0f) continue;      // (that driver was shot a moment ago: npc_hit)
        const float d = glm::distance(v.pos, cam);
        if (d < kNpcCarBodyReach) near_.push_back({ d, int(i), int(i), 0, 1000u + uint32_t(v.id) });
    }
    // (VIBE_NPC_NO_RIDERS=1: nobody in the cars - to compare a picture with and without them)
    if (static const bool none = std::getenv("VIBE_NPC_NO_RIDERS") != nullptr; none)
        near_.erase(std::remove_if(near_.begin(), near_.end(), [](const Who& w) { return w.car >= 0; }), near_.end());
    std::sort(near_.begin(), near_.end(), [](const Who& a, const Who& b) { return a.d < b.d; });
    if (near_.size() > size_t(kNpcBodies)) near_.resize(size_t(kNpcBodies));
    // ---- a body each: the one it had last frame, or a free one (which starts afresh)
    static std::vector<int> body_of;
    body_of.assign(near_.size(), -1);
    for (size_t k = 0; k < near_.size(); ++k) {
        const uint32_t id = near_[k].id;
        for (size_t b = 0; b < npc_bodies_.size(); ++b) if (npc_bodies_[b].id == id) { body_of[k] = int(b); npc_bodies_[b].present = true; break; }
    }
    for (MpAvatar& a : npc_bodies_) if (!a.present) a.id = 0;
    for (size_t k = 0; k < near_.size(); ++k) {
        if (body_of[k] >= 0) continue;
        for (size_t b = 0; b < npc_bodies_.size(); ++b) {
            MpAvatar& a = npc_bodies_[b];
            if (a.id) continue;
            a.id = near_[k].id;
            a.present = true; a.fresh_pose = true; a.unarmed = true;
            a.palette = a.palette_prev = -1; a.pose_rows.clear(); a.wounds = {}; a.wound_next = 0; a.lod = 0; a.skipped = 0; a.skip_dt = 0.0f;
            if (a.animator) a.animator->reset();
            body_of[k] = int(b);
            break;
        }
    }

    // ---- the animators' inputs
    struct Posed { MpAvatar* a; anim::CharacterAnimationInput in; net::RemoteFrame rf; bool skip; int view = -1; bool person = false; anim::limb::World lw; };
    std::vector<Posed> posed;
    posed.reserve(near_.size());
    const anim::IAnimationRuntime& art = *anim_set_.runtime;
    const int hj = art.rig()[anim::Role::Hips];
    const glm::vec3 rest = hj >= 0 ? art.skeleton().rest_pos[size_t(hj)] : glm::vec3(0.0f, 0.95f, 0.0f);
    static double life_now = 0.0;                  // (this machine's own clock for what is only looks)
    life_now += double(dt);
    // THE BAR'S CROWD (2026-12-07; engine/bar_crowd.h, docs/animation/actions.md "Dancing" and "Groups at the bar"):
    // worked out once a frame for the people shown. Who dances on the floor (style 13) gets a dance clip of the
    // set's (dance_*, cooked to the beat) and a place in it from the track's beat; who stands with others at the
    // beach bar (style 6, beach dress) belongs to a group - turned to its middle, talking by turns, listening,
    // laughing, a toast, a greeting for who has just come. Nothing of it is sent: every machine works it out
    // from the same views and beat. bc_dance / bc_role: one per near_ entry (clip -1 / Doing::Alone: none).
    static std::vector<barcrowd::DanceNow> bc_dance;
    static std::vector<barcrowd::Role> bc_role;
    static std::vector<uint32_t> bc_wave;      // (a wave to give: its gesture number, 0 none)
    static std::vector<uint8_t> bc_leave;      // (has just left a group)
    static std::vector<barcrowd::Member> bc_mem;
    static std::vector<barcrowd::Dancer> bc_dan;
    static std::vector<int> bc_mk, bc_dk;
    static float bc_stood[npc::kMaxViews] = {};
    static uint32_t bc_seen[npc::kMaxViews] = {};
    static uint32_t bc_frame = 0;
    ++bc_frame;
    bc_dance.assign(near_.size(), barcrowd::DanceNow{});
    bc_role.assign(near_.size(), barcrowd::Role{});
    {
        static const bool kNoClips = std::getenv("VIBE_NO_DANCE_CLIPS") != nullptr;      // (the bar's people as before: the procedural dance, the talking hand)
        static const bool kNoDance = std::getenv("VIBE_NO_BEACH_DANCE") != nullptr;
        const bool have_dances = !kNoClips && art.find_clip(barcrowd::kDances[0].name) >= 0;
        const bool have_talk = !kNoClips && art.find_clip("grp_listen") >= 0;
        const BeachPartyNow& P = beach_party_now();
        bc_mem.clear(); bc_dan.clear(); bc_mk.clear(); bc_dk.clear();
        for (size_t k = 0; k < near_.size(); ++k) {
            if (near_[k].car >= 0) continue;
            const npc::View& v = npc_views_[size_t(near_[k].view)];
            if (v.kind != npc::Kind::Person || v.hidden || v.id >= npc::kMaxViews) continue;
            // (how long this person has stood where he stands: a greeting is for who has just come)
            const bool stands = v.pose == npc::Pose::Stand && v.act == npc::Act::None;
            bc_stood[v.id] = (bc_seen[v.id] + 1u == bc_frame && stands) ? bc_stood[v.id] + dt : 0.0f;
            bc_seen[v.id] = bc_frame;
            if (!stands || npc::mood_of(v.mood) != npc::Mood::Calm) continue;
            if (v.style == 13 && have_dances && !kNoDance && P.slot > beachparty::Day && P.beat.on) {
                bc_dan.push_back({ uint32_t(v.id), v.pos.x, v.pos.z }); bc_dk.push_back(int(k));
            } else if (v.style == 6 && have_talk && npc::dress_of(v.look) == npc::Dress::Beach && bc_mem.size() < size_t(barcrowd::kMaxGroup)) {
                barcrowd::Member m;
                m.who = v.id; m.x = v.pos.x; m.z = v.pos.z; static const bool kToastTest = std::getenv("VIBE_TEST_BAR_TOAST") != nullptr;
                m.cup = (v.item & 15) == uint8_t(npc::Item::Cup) || kToastTest;      // (the toast's test: everybody in a group has a glass) m.stood = bc_stood[v.id];
                bc_mem.push_back(m); bc_mk.push_back(int(k));
            }
        }
        if (!bc_dan.empty()) {
            static std::vector<barcrowd::DanceNow> out;
            out.assign(bc_dan.size(), barcrowd::DanceNow{});
            barcrowd::assign_dances(bc_dan.data(), int(std::min<size_t>(bc_dan.size(), 64)), P.beat.beats, P.beat.bpm, int(P.slot), out.data());
            // VIBE_TEST_DANCE=<clip>: every dancer dances that one (each at his own beat into it: captures)
            static const char* kOne = std::getenv("VIBE_TEST_DANCE");
            if (kOne)
                for (int c = 0; c < barcrowd::kDanceCount; ++c)
                    if (std::strcmp(barcrowd::kDances[c].name, kOne) == 0)
                        for (auto& o : out) { const barcrowd::DanceClip& dc = barcrowd::kDances[c]; o.time = std::fmod(float(P.beat.beats) * barcrowd::kClipBeat * barcrowd::tempo_fit(dc, P.beat.bpm).mult + float(&o - out.data()) * barcrowd::kClipBeat, float(dc.beats) * barcrowd::kClipBeat); o.clip = c; }
            for (size_t i = 0; i < bc_dan.size() && i < 64; ++i) bc_dance[size_t(bc_dk[i])] = out[i];
        }
        if (!bc_mem.empty()) {
            static std::vector<barcrowd::Role> out;
            out.assign(bc_mem.size(), barcrowd::Role{});
            static const float kToastEvery = std::getenv("VIBE_TEST_BAR_TOAST") ? float(std::atof(std::getenv("VIBE_TEST_BAR_TOAST"))) : barcrowd::kToastEvery;      // VIBE_TEST_BAR_TOAST=<s>: the bar's groups toast every <s> seconds (captures)
            barcrowd::plan_groups(bc_mem.data(), int(bc_mem.size()), life_now, out.data(), std::max(kToastEvery, barcrowd::kToastS + 0.5f));
            for (size_t i = 0; i < bc_mem.size(); ++i) {
                barcrowd::Role r = out[i];
                if (r.look >= 0) r.look = bc_mk[size_t(r.look)];         // (from the member's index to near_'s)
                if (r.group >= 0) r.group = bc_mk[size_t(r.group)];
                bc_role[size_t(bc_mk[i])] = r;
            }
        }
        // (who leaves a group waves as he goes, and the one of it nearest him waves back - once, in the first second)
        static double bc_grouped[npc::kMaxViews] = {};
        static uint32_t bc_wave_seq[npc::kMaxViews] = {};
        static double bc_wave_until[npc::kMaxViews] = {};
        bc_wave.assign(near_.size(), 0u);
        bc_leave.assign(near_.size(), 0);
        for (size_t k = 0; k < near_.size(); ++k) {
            if (near_[k].car >= 0) continue;
            const npc::View& v = npc_views_[size_t(near_[k].view)];
            if (v.id >= npc::kMaxViews) continue;
            if (bc_role[k].group >= 0) { bc_grouped[v.id] = life_now; continue; }
            if (v.pose != npc::Pose::Walk || life_now - bc_grouped[v.id] > 1.0 || bc_grouped[v.id] <= 0.0) continue;
            bc_grouped[v.id] = -1.0;
            bc_leave[k] = 1;
            float bd = 3.0f; int best = -1;
            for (size_t j = 0; j < near_.size(); ++j) {
                if (bc_role[j].group < 0) continue;
                const float d = glm::distance(npc_views_[size_t(near_[j].view)].pos, v.pos);
                if (d < bd) { bd = d; best = int(j); }
            }
            if (best >= 0) { const uint16_t o = npc_views_[size_t(near_[size_t(best)].view)].id; if (o < npc::kMaxViews) { bc_wave_seq[o] = 60000u + v.id; bc_wave_until[o] = life_now + 2.5; } }
        }
        for (size_t k = 0; k < near_.size(); ++k) {
            if (near_[k].car >= 0) continue;
            const uint16_t id = npc_views_[size_t(near_[k].view)].id;
            if (id < npc::kMaxViews && life_now < bc_wave_until[id]) bc_wave[k] = bc_wave_seq[id];
        }
    }
    // DRESSED FOR THE WAY HOME (2026-12-11, agent "dress"; engine/beach_dress.h): a beach DAY guest (look byte bits 7 and 3 clear)
    // off the sand or after dusk wears the street's clothes - changed only while off screen or beyond 40 m, with two lines and a
    // hold against back and forth. This machine's own decision from the person's place and the clock: nothing on the wire.
    beachdress::State* const bd_state = g_bd_state; int16_t* const bd_look = g_bd_look;
    static const bool kNoHomeDress = std::getenv("VIBE_NO_HOME_DRESS") != nullptr;      // VIBE_NO_HOME_DRESS=1: beach guests keep their beachwear everywhere (as before 2026-12-11)
    static const bool kLogDress = std::getenv("VIBE_LOG_DRESS") != nullptr;            // VIBE_LOG_DRESS=1: a line when a beach guest changes, where and why
    const bool bd_home = globe::current().home && !kNoHomeDress;
    for (const npc::View& v : npc_views_) {
        if (v.kind != npc::Kind::Person || v.id >= npc::kMaxViews) continue;
        const bool day_guest = npc::dress_of(v.look) == npc::Dress::Beach && (v.look & 0x88u) == 0u;
        if (!day_guest || !bd_home) { bd_look[v.id] = -1; continue; }
        beachdress::State& s = bd_state[v.id];
        if (bd_look[v.id] != int16_t(v.look)) { beachdress::start(s, v.pos.x, v.pos.z, g_npc_hours); bd_look[v.id] = int16_t(v.look); continue; }
        const glm::vec3 c = v.pos + glm::vec3(0.0f, 0.9f, 0.0f);
        const glm::vec4 cl = current_frame_view_.vp * glm::vec4(c, 1.0f);
        const float m = 1.0f * std::abs(current_frame_view_.proj[0][0]);      // (a margin of about a metre round the person)
        const bool on_screen = cl.w > 0.0f && std::abs(cl.x) <= cl.w + m && std::abs(cl.y) <= cl.w + m;
        const bool unseen = v.hidden || !on_screen || glm::distance(v.pos, cam) > beachdress::kFar;
        const bool was = s.street;
        beachdress::step(s, v.pos.x, v.pos.z, g_npc_hours, unseen, dt);
        if (kLogDress && s.street != was)
            log::infof("[dress] guest %d -> %s at (%.0f, %.0f), %.2f h, %.0f m from the eye, %s", int(v.id), s.street ? "street clothes" : "beachwear",
                       double(v.pos.x), double(v.pos.z), double(g_npc_hours), double(glm::distance(v.pos, cam)), on_screen ? "on screen" : "off screen");
    }
    for (size_t k = 0; k < near_.size(); ++k) {
        if (body_of[k] < 0) continue;
        MpAvatar& a = npc_bodies_[size_t(body_of[k])];
        const npc::View& v = npc_views_[size_t(near_[k].view)];
        // TALKED TO (people/talk.cpp): what she plays, where she looks, her face and hands - set below where each is
        const TalkPerson* tp = (near_[k].car < 0 && v.kind == npc::Kind::Person) ? talk_person(v.id) : nullptr;
        // WHO IT IS TO LOOK AT (player_body.cpp people_look): the agent and its look byte - the same on
        // every machine; a car's driver that the NPC engine does not have is the car's. Dressed as the
        // NPC engine says (npc::Dress); a police car's driver is a police officer in uniform (npc.h driver_look - he was a
        // soldier of the base off duty, in civilian clothes, until 2026-12-10).
        a.person = ((uint32_t(v.id) + (v.kind == npc::Kind::Car ? 1000u : 0u)) << 8 | uint32_t(v.kind == npc::Kind::Car ? npc::driver_look(v.look, v.style) : v.look)) + 1u;
        a.dress = v.kind == npc::Kind::Person ? uint8_t(npc::dress_of(v.look)) : uint8_t((v.style & npc::kCarPolice) ? npc::Dress::Garrison : npc::Dress::Civilian);
        if (v.kind == npc::Kind::Person && v.id < npc::kMaxViews && bd_look[v.id] >= 0 && bd_state[v.id].street) a.dress |= kDressStreet;      // (DRESSED FOR THE WAY HOME, above)
        const uint8_t build_was = a.build;
        a.build = uint8_t(people_body_build(a.person, a.dress));       // (the body its pose is put on - and drawn with)
        if (build_was != a.build && a.pose_rows.size()) a.fresh_pose = true;      // (another body - the way home's clothes can be another face: no blur from the last one)
        a.palette_prev = a.fresh_pose ? -1 : a.palette;
        a.palette = -1;
        if (!a.animator) { a.animator = std::make_unique<anim::CharacterAnimator>(anim_set_); apply_anim_tuning(a.animator->tuning); a.fresh_pose = true; }
        // THE WAY AHEAD FOR THE BODY (2026-12-11, agent "npcturn"; the owner: "when they make a turn it looks very robotic" -
        // the animation's half of docs/ARCHITECTURE.md "Turning corners"). The motion matcher was asked with the path the
        // PLAYER's movement model predicts from the velocity now: a corner was in the request only once the body turned, a
        // stop once it slowed. Now, for the people near (levels 0 - 1) on foot: the walker's planned way 1/3, 2/3 and 1 s on
        // (npc/walk_ahead.h through engine/npc_future.h, the drawn view's lag and the slot's age counted), or - no plan, and on
        // a client, where the plans are the host's - the drawn motion carried on (anim/future_path.h future_from_motion: its
        // yaw rate and acceleration, smoothed here). What it changes: the request (in.future), the lean into a turn before it,
        // the wish (the planned speed 0.2 s on: zero at a stop - the feet take over - and zero while a start's first turn
        // is still to be made), a person's own walking clip handed to the matcher through a bend or into a stop (below,
        // HOLD WHAT IS SHOWN), and the hips following a turn on the spot sooner (turn_start).
        // VIBE_OLD_TURN_ANIM=1: as before (the path side's own switch is VIBE_OLD_TURNS). VIBE_LOG_NPC_TURN=1: the cost.
        static const bool kOldTurnAnim = std::getenv("VIBE_OLD_TURN_ANIM") != nullptr;      // VIBE_OLD_TURN_ANIM=1: the NPC bodies' motion matching without their way ahead (as before 2026-12-11, to compare)
        anim::Future fut;
        bool has_fut = false;
        {
            static float tr_yaw[kNpcBodies], tr_speed[kNpcBodies], tr_rate[kNpcBodies], tr_acc[kNpcBodies];
            static uint32_t tr_of[kNpcBodies] = {};
            const size_t tb = size_t(body_of[k]);
            if (a.fresh_pose || tr_of[tb] != a.id) { tr_of[tb] = a.id; tr_yaw[tb] = v.yaw; tr_speed[tb] = v.speed; tr_rate[tb] = 0.0f; tr_acc[tb] = 0.0f; }
            if (dt > 1e-4f) {
                const float e = 1.0f - std::exp(-dt / 0.15f);
                tr_rate[tb] += (std::clamp(std::remainder(v.yaw - tr_yaw[tb], 6.2831853f) / dt, -8.0f, 8.0f) - tr_rate[tb]) * e;
                tr_acc[tb] += (std::clamp((std::abs(v.speed) - std::abs(tr_speed[tb])) / dt, -6.0f, 6.0f) - tr_acc[tb]) * e;
            }
            tr_yaw[tb] = v.yaw; tr_speed[tb] = v.speed;
            const bool on_foot = near_[k].car < 0 && v.kind == npc::Kind::Person && v.act == npc::Act::None &&
                                 (v.pose == npc::Pose::Walk || v.pose == npc::Pose::Run || v.pose == npc::Pose::Stand);
            if (!kOldTurnAnim && on_foot && a.lod <= 1 && anim_set_.db.ok()) {
                const auto t0 = std::chrono::steady_clock::now();
                const float hz[anim::MotionSchema::kHorizons] = { anim_set_.db.horizon(0), anim_set_.db.horizon(1), anim_set_.db.horizon(2) };
                anim::MotionNow mn;
                mn.pos = glm::vec2(v.pos.x, v.pos.z);
                mn.yaw = v.yaw;
                mn.vel = glm::vec2(std::sin(v.yaw), -std::cos(v.yaw)) * v.speed;
                mn.yaw_rate = tr_rate[tb];
                mn.accel = tr_acc[tb];
                npc::WalkAhead wa{}; npc::WalkStop ws; float lag = 0.0f;
                if (npc_->walk_ahead(v.id, wa, &ws, &lag)) {
                    const float age = float(std::max(npc_->step_count() - 1 - int(ws.step), 0)) * npc::kStep;
                    has_fut = npcfuture::from_walk(wa, ws, lag, age, mn, hz, fut);
                }
                if (!has_fut && v.pose != npc::Pose::Stand) { fut = anim::future_from_motion(mn, hz); has_fut = true; }
                g_turn_cost.ns += double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
                ++g_turn_cost.n; if (has_fut && fut.planned) ++g_turn_cost.planned;
            }
            // (and what the animator's whole update of a walker near by cost last frame - the same with VIBE_OLD_TURN_ANIM, to compare)
            if (v.pose == npc::Pose::Walk && near_[k].car < 0 && a.lod <= 1 && !a.fresh_pose) {
                const anim::AnimDebug& ad = a.animator->debug();
                g_turn_cost.upd_ms += double(ad.update_ms); ++g_turn_cost.upd_n;
                g_turn_cost.searches += ad.searches - std::min(ad.searches, g_turn_searches[tb]);
            }
            g_turn_searches[tb] = a.animator->debug().searches;
            if (static const bool lg = std::getenv("VIBE_LOG_NPC_TURN") != nullptr; lg && frame_number_ >= g_turn_cost.log_frame + 600) {      // VIBE_LOG_NPC_TURN=1: what the NPC bodies' way ahead costs, and a walker's whole animation update (every 600 frames)
                g_turn_cost.log_frame = frame_number_;
                log::infof("[npcturn] %s: way ahead %.2f us a body (read + build; %llu body-frames, %.0f %% from a plan); a near walker's animation update %.1f us, %.2f searches a walker-frame (%llu walker-frames)",
                           kOldTurnAnim ? "OLD" : "new", g_turn_cost.n ? g_turn_cost.ns / 1000.0 / double(g_turn_cost.n) : 0.0, (unsigned long long)g_turn_cost.n,
                           g_turn_cost.n ? 100.0 * double(g_turn_cost.planned) / double(g_turn_cost.n) : 0.0,
                           g_turn_cost.upd_n ? 1000.0 * g_turn_cost.upd_ms / double(g_turn_cost.upd_n) : 0.0,
                           g_turn_cost.upd_n ? double(g_turn_cost.searches) / double(g_turn_cost.upd_n) : 0.0, (unsigned long long)g_turn_cost.upd_n);
                g_turn_cost = TurnCost{ .log_frame = frame_number_ };
            }
        }
        // WHAT IT PLAYS. Most of what the station's people do is a clip made for it, round and
        // round (docs/animation/actions.md): at the bar, eating or talking at a table, a
        // cashier, somebody standing about some way of his own, and four ways of walking
        // besides the plain one. `loop_nm`: that clip, or null (the plain walk and stand, the
        // plain seat).
        const anim::IAnimationRuntime& rtm0 = *anim_set_.runtime;
        const bool run = v.pose == npc::Pose::Run;
        // (VIBE_NPC_NO_LIFE=1: everybody as the clip has them, nobody in particular - to compare)
        static const bool kNoLife = std::getenv("VIBE_NPC_NO_LIFE") != nullptr;
        static const int kGesture = std::getenv("VIBE_NPC_GESTURE") ? std::clamp(std::atoi(std::getenv("VIBE_NPC_GESTURE")), 0, int(anim::Gesture::Count) - 1) : 0;
        const char* loop_nm = nullptr;
        float bc_time = -1.0f;          // (THE BAR'S CROWD: where in its clip a dancer or a laugh is - set, not run on; -1: the loop's own clock)
        bool bc_group = false;           // (... one of a group at the bar: its clips are not played left for right)
        bool bc_calm_arms = false;       // (... its talker: the listening loop's arms laid over half - engine/talk_calm.h)
        bool loop_seat = false, loop_walk = false;
        // WHO IT IS (anim/person_style.h): where in a loop this person starts, how fast it is
        // played, whether left for right, and - in the animator - a posture, a breath and a
        // restlessness of its own. All from the body's number: the same person every time.
        const uint32_t who_id = a.id * 7919u;
        const anim::PersonStyle who = anim::person_style(who_id);
        // A second clip over part of the body (the animator's clip layer), and which hands are
        // free for a fidget (1 left, 2 right).
        const char* layer_nm = nullptr;
        // HOLD WHAT IS SHOWN (2026-12-02, the owner: "erratic movements"; VIBE_LOG_NPC_ANIM). Two choices of clip
        // here were made afresh every frame from a number that wanders across a line: a way of walking of one's
        // own against the plain walk by the speed - which dips through every turn and at every start, so the
        // clip went off and on again within a twentieth of a second; and a standing idle clip that began the
        // moment somebody stood, for the one step between getting up and walking off. Now the walking clip has
        // two lines (on over half the pace; off once it has been under 0.38 of it for 0.8 s - somebody held up in
        // a crowd walks in starts and stops) and stays what it is for 0.6 s at least, and
        // a standing clip begins after 0.8 s of standing.
        // (2026-12-11, agent "npcturn") A way of walking of one's own is a clip played on the spot while the body is carried
        // and turned: through a corner its feet swung round under a turning statue. With the way ahead known (THE WAY AHEAD
        // FOR THE BODY, above) the plain walk - the motion matcher, which plants the feet and picks a turning step - has the
        // bend (more than kBendOwn radians within the way known) and the last 1.5 s before a stop; the own clip comes back
        // once the way has been straight for kStraightOwn s.
        static float walk_straight[kNpcBodies];
        constexpr float kBendOwn = 0.6f, kStraightOwn = 0.5f;
        static float stand_for[kNpcBodies], walk_dwell[kNpcBodies], walk_low[kNpcBodies];
        static uint8_t walk_own[kNpcBodies];
        static uint32_t hold_of[kNpcBodies] = {};
        bool walk_clip_on = false, stood_a_while = true;
        {
            const size_t hb = size_t(body_of[k]);
            if (a.fresh_pose || hold_of[hb] != a.id) { hold_of[hb] = a.id; stand_for[hb] = 10.0f; walk_dwell[hb] = 10.0f; walk_low[hb] = 0.0f; walk_own[hb] = 0; walk_straight[hb] = 10.0f; }
            stand_for[hb] = (v.pose == npc::Pose::Stand && v.act == npc::Act::None) ? stand_for[hb] + dt : 0.0f;
            stood_a_while = stand_for[hb] > 0.8f;
            const float pace = 1.35f * npc::kPace[v.look % 8], sp = std::abs(v.speed);
            const bool bend = has_fut && (fut.bend > kBendOwn || (fut.stop_in >= 0.0f && fut.stop_in < 1.5f));
            walk_straight[hb] = bend ? 0.0f : walk_straight[hb] + dt;
            walk_dwell[hb] += dt;
            if (v.pose != npc::Pose::Walk || v.act != npc::Act::None) { walk_own[hb] = 0; }
            else {
                walk_low[hb] = sp < 0.38f * pace ? walk_low[hb] + dt : 0.0f;
                const bool want = (walk_own[hb] ? walk_low[hb] < 0.8f : sp > 0.5f * pace) && (walk_own[hb] ? !bend : walk_straight[hb] >= kStraightOwn);
                if (want != (walk_own[hb] != 0) && walk_dwell[hb] > 0.6f) { walk_own[hb] = want ? 1 : 0; walk_dwell[hb] = 0.0f; }
            }
            walk_clip_on = walk_own[hb] != 0;
        }
        anim::LayerMask layer_mask = anim::LayerMask::UpperBody;
        float fidgets = 0.0f;
        uint8_t free_hands = 3;
        // AT A DESK (a seat of style 4; the pavilion): what this person is doing just now - 0
        // typing, 1 reading (a hand on the mouse), 2 leaning back, 3 turned to the neighbour,
        // talking - and who that neighbour is. A turn of 13 s or so each, everybody at a moment
        // of his own, by this machine's clock (the network says "at a desk", not which).
        int desk_do = -1, desk_peer = -1;
        const bool at_desk = near_[k].car < 0 && v.act == npc::Act::None && v.pose == npc::Pose::Sit && v.style == 4;
        if (at_desk) {
            uint32_t hs = uint32_t((life_now + double(v.id) * 5.3) / 13.0) * 2654435761u ^ (uint32_t(v.id) * 40503u);
            hs ^= hs >> 13; hs *= 0x5bd1e995u; hs ^= hs >> 15;
            static const int kDo[10] = { 0, 0, 0, 0, 1, 1, 2, 3, 3, 0 };
            desk_do = kDo[hs % 10u];
            if (static const char* force = std::getenv("VIBE_NPC_DESK"); force) desk_do = std::clamp(std::atoi(force), 0, 3);
            if (desk_do == 3) {
                float bd = 2.0f;
                for (const npc::View& o : npc_views_) {
                    if (o.kind != npc::Kind::Person || o.hidden || o.id == v.id || o.pose != npc::Pose::Sit || o.style != 4) continue;
                    const float d = glm::distance(o.pos, v.pos);
                    if (d < bd) { bd = d; desk_peer = int(o.id); }
                }
                if (desk_peer < 0) desk_do = 1;                  // (nobody beside him: he reads)
            }
        }
        if (near_[k].car < 0 && v.act == npc::Act::None) {
            static const char* kShow = std::getenv("VIBE_NPC_ACT");
            // Somebody who stays does not do one thing for ever: at the bar they drink, talk and
            // sit; at a table eat, drink, talk, lean back; the cashier scans, takes, waits. Each
            // in turn, a quarter of a minute or so, everybody at their own moment (`turn`: this
            // machine's own clock - the network sends where somebody is and what they do, not
            // which clip). A way of WALKING is the person's own and never changes (`look`).
            static double life_clock = 0.0;
            static uint64_t life_frame = ~0ull;
            if (life_frame != frame_number_) { life_frame = frame_number_; life_clock += double(dt); }
            auto turn = [&](int n, double period) { return int((uint32_t(v.id) * 7u + uint32_t((life_clock + double(v.id) * 3.7) / period)) % uint32_t(n)); };
            static const char* kBar[3] = { "bar_sit", "bar_talk", "bar_idle" };
            static const char* kEat[3] = { "table_eat", "table_drink", "table_eat" };
            static const char* kTalk[3] = { "table_talk", "table_idle", "table_drink" };
            static const char* kTill[3] = { "cashier", "cashier_take", "cashier_idle" };
            static const char* kLook[5][2] = { { nullptr, nullptr }, { "look_crossed", "look_around" }, { "look_hips", "look_hips" }, { "look_phone", "look_watch" }, { "look_far", "look_far" } };
            // (2 was "walk_tired" and 6 "walk_swagger" until 2026-11-26: a shuffle at 0.57 m/s with the
            //  body hanging, and a walk with the arms held wide of the body - the two that read as
            //  the walking dead. Both clips are still in the set; nobody walks them.)
            static const char* kWalkClip[8] = { nullptr, "walk_brisk", "walk_relaxed", "walk_pockets", "walk_phone", "walk_relaxed", nullptr, nullptr };
            auto have = [&](const char* nm) { return nm && rtm0.find_clip(nm) >= 0; };
            if (v.pose == npc::Pose::Sit) {
                loop_nm = v.style == 1 ? kBar[turn(3, 17.0)] : v.style == 2 ? kEat[turn(3, 15.0)] : v.style == 3 ? kTalk[turn(3, 16.0)] : nullptr;
                if (!have(loop_nm)) loop_nm = v.style == 1 ? "bar_sit" : v.style == 2 ? "table_eat" : v.style == 3 ? "table_talk" : nullptr;      // (a set cooked before these were made)
                loop_seat = loop_nm != nullptr;
            } else if (v.pose == npc::Pose::Work) {
                loop_nm = v.style == 1 ? kTill[turn(3, 12.0)] : (v.style == 2 || v.car != npc::kNoCar) ? "fuel" : "till";
                // (2026-11-29) Somebody seeing to a thing - a technician at an aircraft, a tank, a
                // bench - does not only press buttons: by turns down on a knee at it, reaching up
                // into it, both hands on a part, lifting something off the floor, noting it down.
                if (v.style == 0 && v.car == npc::kNoCar) {
                    static const char* kSee[] = { "till", "wk_plant", "wk_hang_picture", "wk_slice", "wk_mix", "wk_pickup", "till", "wk_chalkboard", "wk_paint" };
                    const uint32_t ws = uint32_t((life_clock + double(v.id) * 2.9) / 11.0);
                    const char* nm = kSee[(uint32_t(v.id) * 3u + ws * 5u) % (sizeof(kSee) / sizeof(kSee[0]))];
                    if (have(nm)) loop_nm = nm;
                }
                if (!have(loop_nm) && v.style == 1) loop_nm = "cashier";
            } else if (v.pose == npc::Pose::Stand) {
                // (5 points at something, 6 talks in a group, 7 looks at something - the pavilion's and
                //  the pad's people: the arm, the hands and the head are the life layers', the body
                //  stands some way of its own or plainly)
                static const char* kTalkStand[4] = { nullptr, "look_hips", nullptr, "look_crossed" };
                static const char* kWatchStand[4] = { nullptr, "look_hips", nullptr, "look_crossed" };      // (2026-12-09: was look_far first - a hand up over the eyes, 30 cm over the shoulder, at a window or a rail a few metres off: "waving in the air". look_far is the lifeguard's, the spotters' and the gate guard's alone - style 4)
                loop_nm = v.style == 5 ? nullptr : v.style == 6 ? kTalkStand[v.id & 3] : v.style == 7 ? kWatchStand[v.id & 3] : kLook[v.style % 5][v.id & 1];
                if (!have(loop_nm)) loop_nm = v.style >= 5 ? nullptr : kLook[v.style % 5][0];
                // Physical training (style 8, the "drill" spots): the whole squad does the same
                // exercise - warming up, jumping jacks, stretches, lifting - and changes together
                // every 40 s (the world's clock, not the person's).
                if (v.style == 9) loop_nm = have("wk_sweep_b") ? "wk_sweep_b" : nullptr;
                if (v.style == 10) loop_nm = have("wk_rake") ? "wk_rake" : nullptr;
                if (v.style == 11) loop_nm = have("st_signals") ? "st_signals" : nullptr;
                if (v.style == 12) {          // (the beach bar's bartender: mixing, slicing fruit, at the till - by turns)
                    static const char* kBar12[] = { "wk_mix", "wk_slice", "till", "wk_mix" };
                    const char* nm = kBar12[uint32_t((life_clock + double(v.id) * 2.9) / 9.0) % 4u];
                    loop_nm = have(nm) ? nm : nullptr;
                }
                if (v.style == 13 || v.style == 14) loop_nm = nullptr;      // (THE BEACH'S EVENING: a dancer, the DJ - no clip: the beat moves them, below)
                if (v.style == 8) {
                    static const char* kDrill[] = { "ex_warmup", "ex_jacks", "ex_stretch", "ex_lift", "st_flex" };
                    const char* nm = kDrill[uint32_t(life_clock / 40.0) % (sizeof(kDrill) / sizeof(kDrill[0]))];
                    loop_nm = have(nm) ? nm : nullptr;
                }
                // MORE TO DO (2026-11-29; clips of tools: hy-motion vibe_prompts/lively.txt). Somebody
                // who stands does not hold one stance for ever: half the time the stance above, the
                // other half something of a list that goes with how the person is dressed - a
                // stretch, a yawn, a drink, a phone call, reading a paper, looking up at an
                // aircraft; a soldier at ease or with a radio or binoculars; a technician with a
                // clipboard, down on one knee at something, signalling. Which one changes every
                // 13 s or so, at each person's own moment.
                {
                    // (the names: real capture from the CMU database, cooked with --cmu-actions - only
                    //  takes that stay where they stand and last four seconds or more; the st_ / si_
                    //  names of vibe_prompts/lively.txt are text-to-motion clips not made yet - a name
                    //  the set does not have is skipped)
                    // (2026-11-30, the owner: "some people make really weird arm movements. they are just
                    //  waiting". Most of the list was a thing in the hand that is not drawn - a bottle, a
                    //  cup, a phone, a camera, a comb, a jacket, a radio, binoculars, a box, a picture -
                    //  or arms thrown about at nothing (a fly, signals, a wave, flexing). Until those things
                    //  are drawn with the clip only what needs nothing in the hands is played.)
                    // (2026-12-01, "still people weirdly waving their arms when waiting": measured with
                    //  VIBE_LOG_NPC_ARMS at a bus stop - st_stretch_yawn_c, a 6 s stretch with both arms over the
                    //  head, was LOOPED for the whole 13 s turn: arms up, a jump back to its start, arms up again;
                    //  ex_stretch the same. Out: a stretch or a yawn is once, not a way of waiting. And every change
                    //  of clip snapped the arms over - character_animator.cpp action(), calm_blend_.)
                    // (and st_wait_old - CMU 137_32, an old man waiting - is hunched 57 - 73 degrees over a stick that is
                    //  not drawn: the "people bent over the bench", VIBE_LOG_NPC_ODD. Out.)
                    static const char* kCivil[] = { "st_still", "st_wait_strong", "st_look_sky", "st_still", "st_wait_strong" };
                    static const char* kMil[] = { "st_still", "st_wait_strong", "st_at_ease", "st_look_sky", "st_at_ease" };
                    static const char* kTech[] = { "st_still", "st_wait_strong", "st_look_sky", "st_wait_strong" };
                    // (no st_wave: the owner, 2026-12-07 - "the npc waving movement is weird ... with one arm waving. super bad")
                    // (2026-12-08, calm talk - engine/talk_calm.h: the talkers' list was acted capture - a handshake, a purchase,
                    //  somebody upset, a big laugh, explaining with both arms - at full size, a new one every 13 s, with the
                    //  talking hand on top every 7 - 10 s. Now the generated talking and listening loops of the bar's groups.)
                    static const char* kTalkersCalm[] = { "grp_talk_a", "grp_listen", "grp_talk_b", "grp_listen" };
                    static const char* kTalkersOld[] = { "st_laugh_c", "st_happy", "st_handshake", "st_upset", "st_explain", "st_buy" };
                    const bool calm_have = !talkcalm::off() && have("grp_talk_a") && have("grp_listen");
                    const char* const* kTalkers = calm_have ? kTalkersCalm : kTalkersOld;
                    const uint32_t n_talkers = calm_have ? 4u : 6u;
                    const uint32_t slot = uint32_t((life_clock + double(v.id) * 3.7) / 13.0);
                    const uint32_t pickn = uint32_t(v.id) * 11u + slot * 7u;
                    const int dress = (v.look >> 4) & 7;
                    const char* extra = nullptr;
                    if (v.style == 6) { if ((pickn / 3u) % 2u == 0u) extra = kTalkers[pickn % n_talkers]; }
                    else if (v.style >= 8) { }
                    else if (v.style < 5 && (slot + v.id) % 2u == 1u) {
                        extra = dress <= 1 ? kMil[pickn % (sizeof(kMil) / sizeof(kMil[0]))]
                              : dress == 3 ? kTech[pickn % (sizeof(kTech) / sizeof(kTech[0]))]
                              : kCivil[pickn % (sizeof(kCivil) / sizeof(kCivil[0]))];
                    }
                    if (have(extra)) loop_nm = extra;
                }
                // THE CROWD (npc/crowd.h): startled (st_scared) then looking toward the sound; hiding: crouched
                // (below), the scared clip over the upper body - the hands to the head; round a body: looking,
                // at a phone, down on a knee (wk_plant: one knee to the ground), shaken (st_upset).
                switch (npc::mood_of(v.mood)) {
                case npc::Mood::Alert: loop_nm = npc::manner_of(v.mood) == 1 && have("st_scared") ? "st_scared" : nullptr; break;      // (the look layer turns the head to the sound; no hand over the eyes)
                case npc::Mood::Hide: loop_nm = nullptr; break;
                case npc::Mood::Gather: {
                    const uint8_t mn = npc::manner_of(v.mood);
                    if (mn == npc::kRingKneel) loop_nm = have("wk_plant") ? "wk_plant" : nullptr;
                    else if (mn == npc::kRingUpset) loop_nm = have("st_upset") ? "st_upset" : have("st_sad") ? "st_sad" : nullptr;
                    else if (mn == npc::kRingPhone) loop_nm = have("st_phone_dial") ? "st_phone_dial" : "look_phone";
                    else if (mn == npc::kRingWatch) loop_nm = nullptr;      // (looking at the body on the ground: the look layer - was look_far, a hand over the eyes at 3 m)
                    else loop_nm = nullptr;          // (pointing: the arm is the life layers', at View::aim)
                    break; }
                default: break;
                }
            } else if (v.pose == npc::Pose::Walk && walk_clip_on) {
                // (a way of walking of its own once it is under way: its first and last steps are
                //  the plain walk's, which has starts and stops - a walking clip slowed to a
                //  third of its pace is a body wading)
                loop_nm = kWalkClip[v.look % 8]; loop_walk = loop_nm != nullptr;
            }
            if (kShow && v.pose != npc::Pose::Walk && v.pose != npc::Pose::Run && !loop_seat) loop_nm = kShow;
            if (loop_nm && rtm0.find_clip(loop_nm) < 0) { loop_nm = nullptr; loop_seat = loop_walk = false; }
            // COMBINED. On top of that clip, part of the time, another one over part of the body
            // (just stood still - see HOLD WHAT IS SHOWN: the plain stand until it has stood a while; not when frightened)
            if (v.pose == npc::Pose::Stand && !stood_a_while && npc::mood_of(v.mood) == npc::Mood::Calm) loop_nm = nullptr;
            // THE BAR'S CROWD (above, bc_dance / bc_role): a dance of the set at the beat's place; a group's talker,
            // listener or laugher (a laugh from its beginning). Whatever is not in the cooked set stays as before.
            if (bc_dance[k].clip >= 0 && have(barcrowd::kDances[bc_dance[k].clip].name)) {
                loop_nm = barcrowd::kDances[bc_dance[k].clip].name; bc_time = bc_dance[k].time;
            } else if (bc_role[k].doing != barcrowd::Doing::Alone) {
                const barcrowd::Doing d = bc_role[k].doing;
                const char* nm = d == barcrowd::Doing::Talk ? (bc_role[k].variant ? "grp_talk_b" : "grp_talk_a") : d == barcrowd::Doing::Laugh ? "grp_laugh" : "grp_listen";
                if (have(nm)) { loop_nm = nm; bc_group = true; if (d == barcrowd::Doing::Laugh) bc_time = bc_role[k].t; }
                // (calm talk, engine/talk_calm.h: the talker's arms half the listening loop's - half the swing of the talking hands)
                if (d == barcrowd::Doing::Talk && bc_group && !talkcalm::off() && have("grp_listen")) { layer_nm = "grp_listen"; layer_mask = anim::LayerMask::Arms; bc_calm_arms = true; }
            }
            if (tp && !tp->own_clip) { loop_nm = have(tp->clip) ? tp->clip : nullptr; bc_time = -1.0f; bc_group = false; }      // (talked to: the plain stand, or the serve's clip)
            // (a second turn with a period of its own, so the two do not change together):
            // talking hands on somebody who leans back, a head that talks to the neighbour at
            // the bar, a head that looks about on a body that walks or stands, and on a plain
            // seat an upper body with a phone or one that sits at ease.
            auto is = [&](const char* nm) { return loop_nm && std::string(loop_nm) == nm; };
            const int turn2 = turn(3, 9.5);
            if (v.pose == npc::Pose::Sit) {
                fidgets = 1.0f;
                if (at_desk) { fidgets = desk_do == 2 ? 1.0f : 0.3f; free_hands = desk_do == 2 ? 3 : desk_do == 3 ? 0 : 2; }
                else if (v.style == 5 || v.style == 6) { fidgets = 0.3f; }      // (lying on a sunbed or a towel: the held pose, no seated clip over it)
                else if (!loop_nm) {
                    // (2026-11-29, the owner: "many soldiers that are sitting are holding their hand in front of
                    //  them. not holding anything". A third of them played the phone clip with no phone, and
                    //  the list below had a book, a phone, a notebook and a cup - none of them drawn. Until
                    //  those things exist only what needs nothing in the hand is played.)
                    if (v.id % 3 != 0) layer_nm = "sit_idle";
                    // (2026-11-29: and, two turns in three, one of the seated clips' upper body - a
                    //  book, a doze, a phone call, elbows on the knees, a stretch, a notebook, a cup)
                    static const char* kSeat[] = { "si_doze", "si_lean_fwd", "si_stretch", "si_listen", "si_laugh", "si_raise_hand" };
                    const uint32_t sslot = uint32_t((life_clock + double(v.id) * 5.3) / 16.0);
                    if ((sslot + v.id) % 3u != 0u) {
                        const char* nm = kSeat[(uint32_t(v.id) * 5u + sslot * 3u) % (sizeof(kSeat) / sizeof(kSeat[0]))];
                        if (have(nm)) { layer_nm = nm; free_hands = 0; }
                    }
                } else if (is("table_idle") && turn2 == 0) { layer_nm = "table_talk"; layer_mask = anim::LayerMask::Arms; }
                else if ((is("bar_idle") || is("bar_sit")) && turn2 == 0) { layer_nm = "bar_talk"; layer_mask = anim::LayerMask::Head; }
                // (the hand with the fork or the glass is the right one)
                if (is("table_eat") || is("table_drink") || is("bar_sit")) free_hands = 1;
            } else if (v.pose == npc::Pose::Work) {
                fidgets = is("cashier_idle") ? 0.8f : 0.25f;
                free_hands = is("cashier_idle") ? 3 : 1;
            } else if (v.pose == npc::Pose::Stand) {
                fidgets = 1.0f;
                if (is("look_phone")) free_hands = 0;
                else if (is("look_far")) free_hands = 1;
                if (v.style < 5 && stood_a_while && (!loop_nm || is("look_hips") || is("look_far")) && turn2 == 0) { layer_nm = have("look_around") ? "look_around" : "look_crossed"; layer_mask = anim::LayerMask::Head; }
                if (v.style == 6) fidgets = 0.5f;
                if (v.style == 5 || v.style == 7) fidgets = 0.3f;
                if (v.style == 12) fidgets = 0.0f;      // (the bartender's hands are at work - 2026-12-07: a head scratch / neck rub over the shaker put the forearm through her head)
                if (v.style == npc::kStyleGuard) { fidgets = 0.0f; free_hands = 0; layer_nm = nullptr; }      // (a guard: both hands on the rifle, no clip over the arms - ARMED GUARDS)
                if (npc::mood_of(v.mood) != npc::Mood::Calm) { fidgets = 0.0f; layer_nm = nullptr; }
                if (npc::mood_of(v.mood) == npc::Mood::Hide) { layer_nm = "st_scared"; layer_mask = anim::LayerMask::UpperBody; free_hands = 0; }
            } else if (v.pose == npc::Pose::Walk && std::abs(v.speed) > 0.3f) {
                // (walking, the head is the walk's own, and glances about by the look layer. Until
                //  2026-11-26 a third of the time the head of "look_around" was laid over the walk: a
                //  head turning on a clock of its own over a body that walks on.)
                if (is("walk_phone")) free_hands = 1;
            }
            if (!have(layer_nm)) layer_nm = nullptr;
            if (tp) { layer_nm = nullptr; fidgets = 0.0f; }      // (talked to: no head that looks about, no hand to the hair)
        }
        const glm::vec3 fwd(std::sin(v.yaw), 0.0f, -std::cos(v.yaw));
        net::PlayerState s{};
        s.px = v.pos.x; s.py = v.pos.y + game::Player::kHalfExtents.y; s.pz = v.pos.z;
        // (on a seat with a clip: the model stands on the floor in front of it, the clip sits)
        if (loop_seat) s.py -= float(npc::kSeatHeightCm[v.style == 1 ? 1 : 0]) * 0.01f;
        s.vx = fwd.x * v.speed; s.vz = fwd.z * v.speed;
        s.yaw = v.yaw; s.flags = net::kFlagGround;
        // THE BEACH'S EVENING (2026-12-06; engine/beach_party.h dance_pose): somebody on the dance floor (style 13) and the
        // DJ (14) move to the beat of the track that plays - no clip: the whole body shifts and turns a little (here), the
        // knees dip, the shoulders twist against the hips, the hands and the head go with it (below, through the
        // animator's own inputs). Each person has a way, a size and a lag of his own. Without a beat they stand.
        beachparty::Dance dnc; bool dances = false;
        if (v.pose == npc::Pose::Stand && (v.style == 13 || v.style == 14) && v.act == npc::Act::None && near_[k].car < 0 && !run) {
            const BeachPartyNow& P = beach_party_now();
            static const bool kNoDance = std::getenv("VIBE_NO_BEACH_DANCE") != nullptr;      // the beach bar's dancers and its DJ stand still
            if (v.style == 14) { dnc = beachparty::dj_pose(P.beat.beats, P.slot > beachparty::Day ? P.energy : 0.0f); dances = !kNoDance; }
            else if (P.slot > beachparty::Day && P.beat.on && !kNoDance && bc_dance[k].clip < 0) { dnc = beachparty::dance_pose(P.beat.beats, uint32_t(v.id), P.energy); dances = true; }
            if (dances) {
                s.px += std::cos(v.yaw) * dnc.sway; s.pz += std::sin(v.yaw) * dnc.sway;
                s.yaw = v.yaw + dnc.turn;
            }
        }
        // THE BAR'S CROWD: a group's people turn to its middle (a greeting's two to each other), eased - and back to
        // where the NPC engine faces them when it is over; a hug's two step toward each other and back.
        const auto hug_env = [](float t) { return glm::smoothstep(0.0f, 0.6f, t) * (1.0f - glm::smoothstep(2.6f, 3.2f, t)); };
        {
            static float face_yaw[kNpcBodies];
            static uint32_t face_of[kNpcBodies] = {};
            const size_t fb = size_t(body_of[k]);
            const barcrowd::Role& R = bc_role[k];
            if (a.fresh_pose || face_of[fb] != a.id || v.pose != npc::Pose::Stand) { face_of[fb] = a.id; face_yaw[fb] = v.yaw; }
            float want = v.yaw;
            if (R.face) {
                const float dx = R.face_x - v.pos.x, dz = R.face_z - v.pos.z;
                if (dx * dx + dz * dz > 0.04f) want = std::atan2(dx, -dz);
            }
            // A GUARD AT HIS POST (npc.h ARMED GUARDS, 2026-12-09) turns to watch the player who comes within kGuardWatch m - at a
            // guard's pace (slower than a talker's turn), back to his post's way when the player has gone. This machine's own player.
            constexpr float kGuardWatch = 25.0f;
            static const bool kNoWatch = std::getenv("VIBE_GUARD_NO_WATCH") != nullptr;      // VIBE_GUARD_NO_WATCH=1: guards keep their post's way when the player comes near (side views of the low ready)
            const bool watch = !kNoWatch && v.style == npc::kStyleGuard && npc::dress_of(v.look) == npc::Dress::Soldier && near_[k].car < 0 &&
                               glm::distance(glm::vec2(player_.position.x, player_.position.z), glm::vec2(v.pos.x, v.pos.z)) < kGuardWatch;
            if (watch) want = std::atan2(player_.position.x - v.pos.x, -(player_.position.z - v.pos.z));
            face_yaw[fb] += std::remainder(want - face_yaw[fb], 6.2831853f) * std::min(1.0f, dt * (v.style == npc::kStyleGuard ? 1.6f : 2.5f));
            if (R.doing != barcrowd::Doing::Alone || std::abs(std::remainder(face_yaw[fb] - v.yaw, 6.2831853f)) > 0.01f) s.yaw = face_yaw[fb];
            if (R.doing == barcrowd::Doing::Hug && R.look >= 0) {
                const glm::vec3 o = npc_views_[size_t(near_[size_t(R.look)].view)].pos;
                const glm::vec2 d(o.x - v.pos.x, o.z - v.pos.z);
                const float L = glm::length(d);
                const float step = std::clamp((L - 0.42f) * 0.5f, 0.0f, 0.55f) * hug_env(R.t);
                if (L > 1e-3f) { s.px += d.x / L * step; s.pz += d.y / L * step; }
            }
        }
        // ARMED AND AIMING (wanted_world.cpp: an armed person who fires, or has just): turned to the target, the rifle up
        glm::vec3 aim_at(0.0f);
        const bool aims = near_[k].car < 0 && npc::armed::armed_now(v) && v.act == npc::Act::None && v.pose != npc::Pose::Sit && wanted_npc_aim(near_[k].view, aim_at);
        if (aims) {
            const glm::vec3 d = aim_at - (v.pos + glm::vec3(0.0f, 1.5f, 0.0f));
            const float hd = glm::length(glm::vec2(d.x, d.z));
            if (hd > 0.3f) { s.yaw = std::atan2(d.x, -d.z); s.pitch = std::atan2(d.y, hd); }
        }
        s.move = (v.pose == npc::Pose::Walk || run) ? net::kMoveFwd : 0;
        if (run) s.move |= net::kMoveSprint;
        anim::CharacterAnimationInput in;
        net::RemoteFrame rf = net::remote_animation_input(s, in, 1.0f);      // (the model's own size: theirs is their look's - not a player's soldier)
        in.body_rest = people_ ? people_->rest_of(a.build) : std::span<const glm::vec3>();      // (what he holds is held by HIS arms: character_animator.cpp arms "THE GUN COMES TO THE ARMS")
        // (the soldiers on the run carry their rifles - only they: running is not being armed. A paramedic
        //  running to somebody wounded - npc/medic.h - had a rifle in his hands, 2026-12-01: the rifle went
        //  with the pose, not with who it is)
        // (and nobody who runs from a shot - THE CROWD, npc/crowd.h; crouched while hiding)
        // (2026-12-09, agent cast2: and the guards at their posts - npc.h ARMED GUARDS, role_of: the rifle at low ready)
        const bool guard_post = v.pose == npc::Pose::Stand && v.style == npc::kStyleGuard && v.act == npc::Act::None && near_[k].car < 0;
        const bool armed_soldier = (run || guard_post) && npc::dress_of(v.look) == npc::Dress::Soldier && npc::mood_of(v.mood) != npc::Mood::Flee;
        // (2026-12-10, WANTED: and whoever aims his rifle now - wanted_world.cpp -, and a police officer out of his car: npc/armed.h armed_now)
        const bool armed_cop = npc::is_police(v.look) && npc::armed::armed_now(v) && near_[k].car < 0 && npc::mood_of(v.mood) != npc::Mood::Flee;
        // (2026-12-10, agent "cops": and whoever has a gun item in his hands - npc.h Item::Rifle / Item::Pistol: the MR-7 is drawn for both,
        //  there is no handgun model yet; the item itself is not drawn as a carried thing)
        const bool gun_item = npc::armed::gun_in_hands(v.item) && near_[k].car < 0 && v.pose != npc::Pose::Sit;
        const bool armed = armed_soldier || aims || armed_cop || gun_item;
        if (npc::mood_of(v.mood) == npc::Mood::Hide && v.pose == npc::Pose::Stand && v.act == npc::Act::None) in.crouch = 1.0f;
        a.unarmed = !armed;
        if (!armed) in.held = anim::HeldItem::None;     // (nothing in the hands)
        in.aiming = aims;
        // THE WEAPON HOLD (2026-12-10, agent "cops"; the owner: "their gun posture is really bad"). An armed person holds THE gun
        // that is drawn (the MR-7: draw_npc_bodies) as a player seen from outside does - tps.cpp held_weapon_def: its fore-end
        // for the support hand, its muzzle and sight, the outside low ready - and the hands are fitted, closed round it and kept
        // on it on his own skeleton by the same chain as the player's (CharacterAnimator::arms, build_fit, wrap_fingers).
        //   standing or walking: the LOW READY - the butt at the lower ribs, the muzzle about 30 degrees down, both hands on;
        //   running: carried low across the body (anim WeaponDef carry_*), as before;
        //   aiming (he fires, or has just): SHOULDERED - the butt in the shoulder's pocket, the line of sight through the
        //   target (in.sight_aim + the aim point), the bore on it.
        // Until then every armed person carried it across the body (carry 1, standing too), the hands fitted to the defaults
        // (the LR-9's fore-end), and an aiming one held it at the eye's frame beside the head (no shouldered pose).
        // VIBE_TEST_NPC_HOLD=<frame>,<frame>..: the hold as before until the first frame, the new one until the next, ... (pictures).
        const bool new_hold = [&] {
            static std::vector<int> sw = [] { std::vector<int> f; if (const char* e = std::getenv("VIBE_TEST_NPC_HOLD")) { std::stringstream ss(e); std::string t; while (std::getline(ss, t, ',')) f.push_back(std::atoi(t.c_str())); } return f; }();      // VIBE_TEST_NPC_HOLD=<frame>,<frame>..: the NPCs' weapon hold as before 2026-12-10 until the first frame, the new one until the next, and so on (before / after pictures in one run)
            if (sw.empty()) return true;
            size_t n = 0; while (n < sw.size() && int(frame_number_) >= sw[n]) ++n;
            return (n & 1u) != 0;
        }();
        // THE SERVICE PISTOL (2026-12-10, agent "kit"): a police officer on foot holds the pistol, in two hands - with Item::Pistol
        // in his hands or with his hands free (armed_now) -; the rifle only with Item::Rifle. Soldiers keep the rifle. Only what
        // is drawn and held: who is armed and who fires is npc/armed.h's, as before. No pistol model: the rifle, as before.
        a.pistol = armed && new_hold && !pistol_gltf_[0].empty() && npc::is_police(v.look) && npc::Item(v.item & 15) != npc::Item::Rifle;
        static const bool kAllPistol = std::getenv("VIBE_TEST_NPC_PISTOL") != nullptr;      // VIBE_TEST_NPC_PISTOL=1: every armed person holds the service pistol (pictures of the two-hand hold on a guard at his post)
        if (kAllPistol && armed && new_hold && !pistol_gltf_[0].empty()) a.pistol = true;
        if (a.pistol) held_pistol_def(a.animator->weapon);
        else if (armed && new_hold) held_weapon_def(a.animator->weapon, true, true);
        else if (armed) a.animator->weapon = anim::default_rifle();
        if (armed) in.carry = new_hold ? (run ? 1.0f : 0.0f) : 1.0f;
        if (aims && new_hold) {
            in.sight_aim = true;
            in.has_aim_point = true;
            in.aim_point = glm::vec3(glm::inverse(rf.model) * glm::vec4(aim_at, 1.0f));
        }
        {   // (his shots kick the gun as a player's do: the animator's recoil, from the shot's timer - wanted_world.cpp)
            static float last_recoil[kNpcBodies] = {};
            static uint32_t shots[kNpcBodies] = {};
            const size_t b = size_t(body_of[k]);
            if (a.recoil_t > last_recoil[b] + 1e-4f) ++shots[b];
            last_recoil[b] = a.recoil_t;
            in.shot_seq = shots[b];
        }
        in.desired_velocity = in.velocity;              // (a stroll, not a soldier's pace)
        if (has_fut) {
            // (THE WAY AHEAD FOR THE BODY, above: the request, and the wish - the planned speed a moment on. A start whose way
            //  leaves more than 0.5 rad off the facing keeps no wish until the body has turned that way, and an arrival has
            //  none in its last steps: standing, the animator's turn in place takes the facing's turn on the feet - the hips
            //  follow after turn_start, each foot steps round - instead of a body turning on the spot above still legs)
            in.has_future = true;
            in.future = fut.traj;
            in.turn_start = 0.30f;
            glm::vec2 w = fut.wish;
            if (std::abs(v.speed) < 0.3f && glm::length(w) > 0.05f && std::abs(std::remainder(std::atan2(w.x, -w.y) - v.yaw, 6.2831853f)) > 0.5f) w = glm::vec2(0.0f);
            in.desired_velocity = glm::vec3(w.x, 0.0f, w.y);
        }
        // Upright. The soldier's walk is a patrol walk: hunched, the head down over a rifle. Somebody
        // strolling to a shop door carries the head up - the spine, neck and head are raised by what
        // the aim's pitch raises them (upper_body), more the faster they walk.
        // (0.42 at a walk until 2026-11-26: that bent the back 7 degrees BACKWARD and tipped the
        //  head back 12 - somebody leaning away from where he goes, the chin in the air. Standing
        //  it was 0.15, which is what levels the head; a walk now gets 0.26.)
        static const float kUp = std::getenv("VIBE_NPC_UPRIGHT") ? float(std::atof(std::getenv("VIBE_NPC_UPRIGHT"))) : 0.26f;
        in.aim_pitch = run ? 0.12f : kUp * (0.56f + 0.44f * glm::clamp(std::abs(v.speed) / 1.35f, 0.0f, 1.0f));
        if (aims) { in.aim_pitch = s.pitch; in.carry = 0.0f; }
        a.seated = false;
        uint8_t lying_settle = 0;      // (lying: the arms whose hands rest - engine/lying_pose.h)
        // On a seat: the hips on it, the animator's seat pose, the hands where they belong.
        auto sit = [&](const glm::mat4& hip, glm::vec3 hand_l, glm::vec3 hand_r, float legs) {
            rf.model = hip * glm::translate(glm::mat4(1.0f), -rest);
            const glm::mat4 inv = glm::inverse(rf.model);
            in.seat_hand_l = glm::vec3(inv * glm::vec4(hand_l, 1.0f));
            in.seat_hand_r = glm::vec3(inv * glm::vec4(hand_r, 1.0f));
            in.seat_legs = legs;
            in.seated = true;
            in.velocity = in.desired_velocity = glm::vec3(0.0f);
            rf.eye = glm::vec3(hip * glm::vec4(0.0f, 0.62f, 0.0f, 1.0f));
            rf.view_inv = hip; rf.view_inv[3] = glm::vec4(rf.eye, 1.0f);
            a.seated = true;
        };
        if (near_[k].car >= 0) {
            // In a car: at its wheel (the hands on it, going round with it) or beside the driver.
            glm::mat4 hip; glm::vec3 hl, hr; float legs = 0.0f;
            anim::CharacterAnimationInput::SeatExtras more;
            if (!npc_car_seat(near_[k].car, near_[k].seat, hip, hl, hr, legs, &more)) { a.present = false; a.id = 0; continue; }      // (that car is not shown)
            sit(hip, hl, hr, legs);
            in.take_seat(more, glm::inverse(rf.model));      // (the wheel's frame, the feet's places, the backrest: this car's own)
            if (static const bool lg = std::getenv("VIBE_LOG_NPC") != nullptr; lg && frame_number_ % 300 == 0)
                log::infof("[npc]   in car %d seat %d: body %u (last frame: level %d, palette %d, drawn %d, mesh %d) at %.1f %.1f %.1f, %.0f m from the eye", near_[k].car, near_[k].seat, a.id, a.lod, a.palette_prev, int(a.drawn), a.mesh_lod, rf.eye.x, rf.eye.y, rf.eye.z, double(near_[k].d));
        } else if (at_desk) {
            // AT A DESK: the seat pose (the body fitted to this chair and this desk by rule, not a
            // clip - no clip's keyboard is where this one is), the hips on the front half of the
            // chair, the wrists where the work is. `v.aim` is the middle of the keyboard's top
            // (the NPC engine has it from the pavilion's file); the mouse lies 30 cm to its left,
            // the screen stands a hand behind it. What the hands do follows desk_do; they go from
            // one place to the next at a hand's pace (eased here: the seat pose puts the wrists
            // exactly where it is told).
            const glm::vec3 right(std::cos(v.yaw), 0.0f, std::sin(v.yaw)), up(0.0f, 1.0f, 0.0f);
            const glm::vec3 K = v.aim;
            // (as far forward on the cushion as it takes to have the keyboard 47 cm before the
            //  hips - elbows bent, not arms held out straight: the chairs stand 55 - 66 cm from it)
            const float sit_fwd = glm::clamp(glm::dot(K - v.pos, fwd) - 0.47f, 0.05f, 0.18f);
            const glm::mat4 hip(glm::vec4(right, 0.0f), glm::vec4(up, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(v.pos + fwd * sit_fwd + up * 0.10f, 1.0f));
            const float t = float(life_now) + float(a.id) * 1.37f;
            glm::vec3 hl, hr; float back = 1.5f, typing = 0.0f;
            if (desk_do == 0) {
                // typing: both wrists before the keys, each wandering a little along them
                hl = K - fwd * 0.105f - right * (0.105f + 0.022f * std::sin(t * 1.3f)) + up * (0.030f + 0.004f * std::sin(t * 7.0f));
                hr = K - fwd * 0.105f + right * (0.105f + 0.022f * std::sin(t * 1.7f + 1.0f)) + up * (0.030f + 0.004f * std::sin(t * 6.1f + 2.0f));
                typing = 1.0f;
            } else if (desk_do == 2) {
                // leaning back: the back into the chair's, the forearms on its armrests
                hl = v.pos - right * 0.265f + fwd * 0.13f + up * 0.215f;
                hr = v.pos + right * 0.265f + fwd * 0.13f + up * 0.215f;
                back = 21.0f;
            } else {
                // reading, or turned to the neighbour: a hand on the mouse (it moves it now and
                // then), the other at rest on the desk's edge
                hl = K - right * (0.30f + 0.020f * std::sin(t * 0.9f)) - fwd * (0.075f + 0.018f * std::sin(t * 1.4f + 0.7f)) + up * 0.032f;
                hr = K + right * 0.17f - fwd * 0.20f + up * 0.022f;
                back = desk_do == 3 ? 9.0f : 6.0f;
            }
            static glm::vec3 desk_l[kNpcBodies], desk_r[kNpcBodies];
            static float desk_back[kNpcBodies], desk_type[kNpcBodies];
            static uint32_t desk_of[kNpcBodies] = {};
            const size_t di = size_t(body_of[k]);
            if (a.fresh_pose || desk_of[di] != a.id) { desk_of[di] = a.id; desk_l[di] = hl; desk_r[di] = hr; desk_back[di] = back; desk_type[di] = typing; }
            const float e = 1.0f - std::exp(-dt / 0.22f);
            desk_l[di] += (hl - desk_l[di]) * e; desk_r[di] += (hr - desk_r[di]) * e;
            desk_back[di] += (back - desk_back[di]) * (1.0f - std::exp(-dt / 0.45f));
            // (the fingers stop while a hand is on its way, and begin when it is there)
            desk_type[di] += ((glm::distance(desk_l[di], hl) < 0.03f ? typing : 0.0f) - desk_type[di]) * e;
            sit(hip, desk_l[di], desk_r[di], 0.0f);
            in.seat_desk = true;
            in.seat_typing = desk_type[di];
            in.seat_back = desk_back[di];
            if (static const bool lg = std::getenv("VIBE_LOG_NPC") != nullptr; lg && frame_number_ % 300 == 0)
                log::infof("[npc]   at a desk: person %d %s, the keyboard %.2f m in front of the hips, %.2f m to the side", int(v.id),
                           desk_do == 0 ? "types" : desk_do == 1 ? "reads" : desk_do == 2 ? "leans back" : "talks to the neighbour",
                           double(glm::dot(K - glm::vec3(hip[3]), fwd)), double(glm::dot(K - glm::vec3(hip[3]), right)));
        } else if (v.pose == npc::Pose::Sit && (v.style == 5 || v.style == 6) && !loop_seat) {
            // ON A SUNBED (style 5) or A TOWEL (6) - THE BEACH, second pass (the owner: "people sit bolt upright on
            // sunbeds"): a held pose, no clip. The seat pose with the whole body tipped back about the hips and the
            // trunk leaning further at the spine, so that the back lies along the raised backrest (make_beach.py
            // sunbed: 32 degrees from level, the seat point on the mattress 0.22 m in front of its hinge) or nearly
            // flat on a towel; the legs along the mattress, heels on it; the hands on the belly or beside the hips.
            // (the pose and its numbers: engine/lying_pose.h - the offline table and the unit tests pose the same body)
            const bool towel = v.style == 6;
            const glm::vec3 right(std::cos(v.yaw), 0.0f, std::sin(v.yaw));
            // (VIBE_LYING_REST_FROM=<frame>: the hands rest on the body / the bed only from that frame on - before it the fixed
            //  places of before 2026-12-10; before / after pictures in one run)
            static const int kRestFrom = std::getenv("VIBE_LYING_REST_FROM") ? std::atoi(std::getenv("VIBE_LYING_REST_FROM")) : 0;      // VIBE_LYING_REST_FROM=<frame>: somebody lying has the hands resting on the body / the bed only from that frame on (before: as until 2026-12-10; before / after pictures in one run)
            const lying::Pose lp = lying::pose(v.pos, fwd, right, towel, (v.id % 3u) != 0u, (v.id % 3u) == 1u ? 0.16f : 0.0f, int(frame_number_) >= kRestFrom);
            lying_settle = lp.settle;
            sit(lp.hip, lp.hand[0], lp.hand[1], 1.0f);
            in.seat_back = lp.back;
            const glm::mat4 inv = glm::inverse(rf.model);
            auto pt = [&](glm::vec3 p) { return glm::vec3(inv * glm::vec4(p, 1.0f)); };
            in.seat_feet = true;
            in.seat_lie_l = lp.lie[0]; in.seat_lie_r = lp.lie[1];
            in.seat_heel_l = pt(lp.heel[0]); in.seat_ball_l = pt(lp.ball[0]);
            in.seat_heel_r = pt(lp.heel[1]); in.seat_ball_r = pt(lp.ball[1]);
            in.seat_fingers_l = glm::mat3(inv) * lp.fingers[0]; in.seat_fingers_r = glm::mat3(inv) * lp.fingers[1];      // (the hands' lie: zero = the animator's own)
            in.seat_palm_l = glm::mat3(inv) * lp.palm[0]; in.seat_palm_r = glm::mat3(inv) * lp.palm[1];
        } else if (v.pose == npc::Pose::Sit && !loop_seat) {
            // (a hand above the cushion's top; the hands on the knees)
            const glm::vec3 right(std::cos(v.yaw), 0.0f, std::sin(v.yaw));
            const glm::mat4 hip(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(v.pos + glm::vec3(0.0f, 0.10f, 0.0f), 1.0f));
            // (on the thighs, a hand's length short of the knee - they were held 36 cm out, over the knees, fingers up)
            sit(hip, glm::vec3(hip * glm::vec4(-0.14f, 0.10f, -0.27f, 1.0f)), glm::vec3(hip * glm::vec4(0.14f, 0.10f, -0.27f, 1.0f)), 0.0f);
        }
        // Something it is in the middle of doing: a clip, played over the time the NPC engine
        // gives the act (npc.h kActTime), the hips carried to the seat this chair or car
        // really has (motion warping: character_animator.h action_*).
        static const char* kActClip[5] = { "", "sit_down", "stand_up", "car_enter", "car_exit" };
        const anim::IAnimationRuntime& rtm = *anim_set_.runtime;
        if (near_[k].car < 0 && v.act != npc::Act::None && v.act <= npc::Act::CarExit) {      // (PutDown / PickUp: no clip - the hands, below)
            const anim::ClipId clip = rtm.find_clip(kActClip[int(v.act)]);
            if (clip >= 0) {
                in.action_clip = clip;
                in.action_time = glm::clamp(v.act_t / npc::kActTime[int(v.act)], 0.0f, 1.0f) * rtm.clip(clip).duration;
                glm::vec3 hips_at = v.aim + glm::vec3(0.0f, 0.10f, 0.0f);
                bool have = true;
                if (v.act == npc::Act::CarEnter || v.act == npc::Act::CarExit) {
                    glm::mat4 hip; glm::vec3 hl, hr; float legs = 0.0f;
                    have = v.car != npc::kNoCar && npc_car_seat(int(v.car), int(v.seat), hip, hl, hr, legs);
                    if (have) hips_at = glm::vec3(hip[3]);
                }
                in.action_warp = have;
                in.action_hips = glm::vec3(glm::inverse(rf.model) * glm::vec4(hips_at, 1.0f));
                in.action_warp_from_start = v.act == npc::Act::StandUp || v.act == npc::Act::CarExit;
                in.action_end_at_origin = in.action_warp_from_start;
                in.has_look_at = false;
            }
        } else if (near_[k].car < 0 && !a.seated && loop_nm) {
            // A loop (see WHAT IT PLAYS above). A walk is played at the pace the body really
            // moves (its own travel left out: the NPC engine moves it), a seat's clip with the
            // hips on this seat.
            const anim::ClipId clip = rtm.find_clip(loop_nm);
            const float dur = std::max(rtm.clip(clip).duration, 0.1f);
            float rate = 1.0f;
            if (loop_walk) {
                const anim::Transform tr = a.animator->action_root(clip, dur);
                const float cs = glm::length(glm::vec2(tr.t.x, tr.t.z)) / dur;
                rate = cs > 0.2f ? glm::clamp(std::abs(v.speed) / cs, 0.4f, 1.8f) : 1.0f;
            }
            // (this person's own place in the loop and own pace - a walk's pace is its feet's -
            //  and, where the clip has no side that matters, left for right)
            if (!loop_walk) rate *= who.rate;
            if (bc_group && bc_role[k].doing == barcrowd::Doing::Talk && !talkcalm::off()) rate *= talkcalm::kTalkRate;      // (calm talk: the talking loop slower)
            if (a.fresh_pose) a.npc_phase = who.phase * dur;
            a.npc_phase = std::fmod(a.npc_phase + dt * rate, dur);
            if (bc_time >= 0.0f) a.npc_phase = std::min(bc_time, dur - 0.02f);      // (THE BAR'S CROWD: on the beat, or a laugh from its start)
            in.action_clip = clip;
            in.action_time = a.npc_phase;
            {
                const std::string nm(loop_nm);
                const bool sided = nm.rfind("cashier", 0) == 0 || nm == "fuel" || nm == "till";      // (the till, the pump are on one side)
                in.action_mirror = who.mirror && !sided && !kNoLife;
                if (bc_group) in.action_mirror = false;      // (a glass, a handshake: the right hand)
            }
            in.action_in_place = loop_walk;
            if (loop_seat) {
                in.action_warp = true; in.action_warp_full = true;
                in.action_hips = glm::vec3(glm::inverse(rf.model) * glm::vec4(v.pos + glm::vec3(0.0f, 0.10f, 0.0f), 1.0f));
                in.velocity = in.desired_velocity = glm::vec3(0.0f);
                // AT THE BAR: the forearms on this counter. The bar clips (bar_sit / bar_talk /
                // bar_idle) were made with a counter of the generator's own - higher and further off:
                // played as they are, the arms stood out straight over this one, the hands in the air.
                // The stool's aim (gasstation.nav, make_gasstation.py stool(rest=...)) is the counter's
                // near edge at its top straight in front; the animator's rest layer puts the hands on it.
                // The counter's edge is 0.47 m in front of the stool's middle: on the middle, the
                // clips' hands reached it only with the arms out straight. Somebody at a bar sits on the
                // front of the stool (8 cm: the seat's radius is 19), leaning in.
                // (a stool is 0.23 m higher than the bar clips' own: the feet go up with the hips, onto its ring - character_animator.h
                //  action_feet_up; 2026-12-10, guns3: held on the floor, the legs ran straight down to it - "stands hunched ... no stool")
                if (v.style == 1) in.action_feet_up = true;
                if (v.style == 1) {
                    const glm::vec3 e = glm::vec3(glm::inverse(rf.model) * glm::vec4(v.aim, 1.0f));
                    if (-e.z > 0.25f && -e.z < 0.9f && v.aim.y > v.pos.y + 0.12f) {
                        in.rest_hands = 3; in.rest_top = e.y; in.rest_edge = -e.z;
                        in.action_hips = glm::vec3(glm::inverse(rf.model) * glm::vec4(v.pos + glm::vec3(0.0f, 0.10f, 0.0f) + fwd * 0.08f, 1.0f));
                    }
                }
            }
        }
        // WHAT THEY CARRY (carry::, at the top of this file): the item in the hands, how it is held,
        // what the hand does with it - and, setting it down or taking it up (the acts), the hands to
        // the place and the body bent down to a low one. From the chest as it was last frame.
        {
            carry::Shown& sh = g_carry_shown[size_t(body_of[k])];
            if (sh.id != a.id || a.fresh_pose) { sh = carry::Shown{}; sh.id = a.id; }
            sh.item = 0;
            {   // (a tool goes with the clip: the broom with the sweeping, the wands with the signals)
                const std::string ln = loop_nm ? loop_nm : "";
                const uint8_t tool = (near_[k].car >= 0 || v.act != npc::Act::None) ? uint8_t(0)
                                   : (ln == "wk_sweep_b" || ln == "wk_sweep" || ln == "wk_push_broom" || ln == "wk_mop") ? uint8_t(1)
                                   : ln == "wk_rake" ? uint8_t(2) : ln == "st_signals" && v.style == 11 ? uint8_t(3) : uint8_t(0);
                if (tool != sh.tool) sh.tool_ok = false;
                sh.tool = tool;
            }
            const int sp2 = art.rig()[anim::Role::Spine2];
            const glm::vec3 C = sh.chest_ok ? sh.chest : (sp2 >= 0 ? art.skeleton().rest_pos[size_t(sp2)] : glm::vec3(0.0f, 1.25f, 0.0f));
            uint8_t item = near_[k].car >= 0 ? uint8_t(0) : uint8_t(v.item & 15);
            if (static const bool kToastTest = std::getenv("VIBE_TEST_BAR_TOAST") != nullptr; kToastTest && !item && bc_role[k].group >= 0) item = uint8_t(npc::Item::Cup);      // (VIBE_TEST_BAR_TOAST: a glass for everybody in a group)
            // (the ways of walking and standing that are at a phone: the phone)
            const bool phone_clip = v.act == npc::Act::None && ((v.pose == npc::Pose::Walk && v.look % 8 == 4) || (v.pose == npc::Pose::Stand && v.style == 3));
            if (!item && near_[k].car < 0 && phone_clip) item = uint8_t(npc::Item::Phone);
            if (run || a.seated || v.pose == npc::Pose::Sit) item = 0;
            if (!a.unarmed) item = 0;                                        // (a guard at his post: the rifle - ARMED GUARDS)
            if (sh.tool) item = 0;                                           // (the hands are the tool's)
            const bool act_item = near_[k].car < 0 && (v.act == npc::Act::PutDown || v.act == npc::Act::PickUp);
            if (act_item && !item) item = uint8_t(v.item >> 4);              // (taking up: what lies there)
            if (tp) item = tp->cup ? uint8_t(npc::Item::Cup) : uint8_t(0);    // (talked to: the drink she brings, nothing else)
            static const bool kNoCarry = std::getenv("VIBE_NPC_NO_CARRY") != nullptr;
            if (kNoCarry) item = 0;
            if (item) {
                const float tl = float(life_now) + float(a.id) * 2.31f;
                float drink = 0.0f, look = 0.0f;
                const bool walking = v.pose == npc::Pose::Walk && std::abs(v.speed) > 0.3f;
                if (item == uint8_t(npc::Item::Cup) && !act_item) {
                    // a sip now and then: every 9 - 15 s, for 2.6 s (not while walking fast)
                    const float per = 9.0f + float(a.id % 7u), ph = std::fmod(tl, per);
                    // (walking faster the sip is let go of gradually - 2026-12-02: cut at 1.0 m/s, and a person
                    //  speeding up through it had the cup at the mouth and at the waist on alternate frames, the
                    //  forearm 62 rad/s; VIBE_LOG_NPC_ANIM)
                    if (ph < 2.6f) drink = glm::clamp(std::sin(ph / 2.6f * 3.14159f) * 1.7f, 0.0f, 1.0f) * (1.0f - glm::smoothstep(0.7f, 1.2f, std::abs(v.speed)));
                }
                // THE BAR'S CROWD: a sip while listening (from the turn's start); a toast - the glass up toward the group's
                // middle, a touch of the glasses, then a drink (bar_crowd.h kToastS)
                float toast_up = 0.0f, toast_t = 0.0f;
                if (item == uint8_t(npc::Item::Cup) && !act_item && bc_role[k].doing == barcrowd::Doing::Sip) {
                    const float t = bc_role[k].t;
                    drink = t < 2.6f ? glm::clamp(std::sin(t / 2.6f * 3.14159f) * 1.7f, 0.0f, 1.0f) : 0.0f;
                }
                if (item == uint8_t(npc::Item::Cup) && !act_item && bc_role[k].doing == barcrowd::Doing::Toast) {
                    toast_t = bc_role[k].t;
                    toast_up = glm::smoothstep(0.0f, 0.9f, toast_t) * (1.0f - glm::smoothstep(1.7f, 2.3f, toast_t));
                    drink = (toast_t > 2.0f && toast_t < 4.2f) ? glm::clamp(std::sin((toast_t - 2.0f) / 2.2f * 3.14159f) * 1.7f, 0.0f, 1.0f) : 0.0f;
                }
                if ((item == uint8_t(npc::Item::Clipboard) || item == uint8_t(npc::Item::Tablet) || item == uint8_t(npc::Item::Phone)) && !act_item) {
                    // read for a while, lowered for a while; a glance at it while walking
                    const float per = 11.0f + float(a.id % 5u), ph = std::fmod(tl, per);
                    look = walking ? (ph < 3.0f ? 1.0f : 0.0f) : (ph < per * 0.62f ? 1.0f : 0.0f);
                    if (phone_clip) look = 1.0f;
                    // (eased: the board comes up over half a second)
                    const float e0 = glm::clamp(ph / 0.5f, 0.0f, 1.0f), e1 = glm::clamp(((walking ? 3.0f : per * 0.62f) - ph) / 0.5f, 0.0f, 1.0f);
                    if (look > 0.5f && !phone_clip) look = std::min(e0, e1);
                }
                if ((item == uint8_t(npc::Item::Binoculars) || item == uint8_t(npc::Item::Camera)) && !act_item) {
                    // (a spotter: up to the eyes for a while - an aircraft - and down again; never while walking)
                    const float per = 14.0f + float(a.id % 6u), ph = std::fmod(tl, per), up = per * 0.6f;
                    look = walking ? 0.0f : glm::clamp(std::min(ph / 0.6f, (up - ph) / 0.6f), 0.0f, 1.0f);
                }
                carry::Hold h = carry::carried(item, C, drink, look);
                auto move = [](carry::Hold& x, const glm::mat4& D) {
                    x.M = D * x.M;
                    for (int s = 0; s < 2; ++s) {
                        x.grip[s] = glm::vec3(D * glm::vec4(x.grip[s], 1.0f));
                        x.fingers[s] = glm::mat3(D) * x.fingers[s];
                        x.palm[s] = glm::mat3(D) * x.palm[s];
                    }
                };
                if (toast_up > 0.0f) {
                    const glm::vec3 mid = glm::vec3(glm::inverse(rf.model) * glm::vec4(bc_role[k].face_x, v.pos.y, bc_role[k].face_z, 1.0f));
                    glm::vec2 dir(mid.x - C.x, mid.z - C.z);
                    const float L = glm::length(dir);
                    dir = L > 1e-3f ? dir / L : glm::vec2(0.0f, -1.0f);
                    const float tap = 0.035f * std::exp(-((toast_t - 1.25f) / 0.12f) * ((toast_t - 1.25f) / 0.12f));
                    const float reach = std::clamp(L - 0.05f, 0.25f, 0.42f) + tap;
                    const glm::vec3 to = C + glm::vec3(dir.x * reach, 0.10f, dir.y * reach);
                    move(h, glm::translate(glm::mat4(1.0f), (to - glm::vec3(h.M[3])) * toast_up));
                }
                if (act_item) {
                    // the hand reaches the place at half the act: setting down, the item is there
                    // from then on; taking up, it was there until then
                    const float u = glm::clamp(v.act_t / npc::kActTime[int(v.act)], 0.0f, 1.0f);
                    float reach = u < 0.5f ? u / 0.5f : (1.0f - u) / 0.5f;
                    reach = reach * reach * (3.0f - 2.0f * reach);
                    const glm::vec3 place = glm::vec3(glm::inverse(rf.model) * glm::vec4(v.aim, 1.0f));
                    const glm::mat4 Md = carry::set_down(item, place);
                    const bool lies = v.act == npc::Act::PutDown ? u >= 0.5f : u < 0.5f;
                    if (lies) { move(h, Md * glm::inverse(h.M)); if (reach < 0.3f) h.hands = 0; }
                    else {
                        glm::mat4 Mi = h.M;
                        Mi[3] = glm::mix(h.M[3], Md[3], reach);
                        for (int c = 0; c < 3; ++c) Mi[c] = glm::vec4(glm::normalize(glm::mix(glm::vec3(h.M[c]), glm::vec3(Md[c]), reach)), 0.0f);
                        move(h, Mi * glm::inverse(h.M));
                    }
                    // (a low place - the floor, a car's boot - is reached by bending down)
                    in.crouch = std::max(in.crouch, glm::clamp((1.0f - place.y) / 0.8f, 0.0f, 1.0f) * reach);
                    in.has_look_at = true; in.look_at = place; in.look_weight = 4.0f; in.look_id = 9;
                }
                in.hold_hands = h.hands;
                for (int s = 0; s < 2; ++s) { in.hold_grip[s] = h.grip[s]; in.hold_fingers[s] = h.fingers[s]; in.hold_palm[s] = h.palm[s]; in.hold_curl[s] = h.curl[s]; }
                in.fidget_arms &= uint8_t(~h.hands);
                if (h.read && !act_item) { in.has_look_at = true; in.look_at = glm::vec3(h.M[3]); in.look_weight = 3.0f; in.look_id = 8; }
                sh.item = item; sh.M = h.M;
            }
        }
        anim::LodInput li;
        li.distance = glm::length(rf.eye - cam);
        li.screen_height = float(swapchain_extent_.height);
        li.tan_half_fov_y = tan_half;
        {
            const glm::vec4 c = current_frame_view_.vp * glm::vec4(rf.eye - glm::vec3(0.0f, 0.7f, 0.0f), 1.0f);
            const float m = 1.25f * c.w + 1.5f;
            li.in_view = c.w > -1.5f && std::abs(c.x) < m && std::abs(c.y) < m;
        }
        li.combat = false;
        li.previous = a.lod;
        a.lod = std::max(anim::select_lod(li), near_[k].d < (li.previous == 0 ? 13.0f : 11.0f) ? 0 : 1);      // (full detail only close by: there are many of them; two lines, not one - 2026-12-02)
        // (behind a wall or a hill for the last two occlusion results - chr_occl.cpp: posed twice a
        //  second only; still posed, so its shadows stay, and its draw is this frame's GPU test)
        if (a.lod < 2 && chr_occl_hidden(a.id)) a.lod = 2;
        in.dt = dt;
        in.variation = a.id * 7919u;
        // (VIBE_LOG_NPC: what each body that is shown plays - a clip by its name, or which of the animator's own poses)
        if (static const bool lg = std::getenv("VIBE_LOG_NPC") != nullptr; lg && frame_number_ % 300 == 0) {
            const char* plays = in.seated ? (near_[k].car >= 0 ? (near_[k].seat == 0 ? "the driver's pose" : "the passenger's pose") : "the seat pose")
                              : in.action_clip >= 0 ? rtm.clip(in.action_clip).name.c_str()
                              : run ? "the motion-matched run" : v.pose == npc::Pose::Walk ? "the motion-matched walk" : "the motion-matched stand";
            log::infof("[npc]   plays: %s %d (pose %d style %d look %d, %.0f m off) - %s at %.2f s%s%s%s; gesture %d (%.2f), head %.2f / %.2f rad (mode %d)", near_[k].car >= 0 ? "in car" : "person", near_[k].car >= 0 ? near_[k].car : int(v.id),
                       int(v.pose), int(v.style), int(v.look), double(near_[k].d), plays, in.action_clip >= 0 ? double(in.action_time) : 0.0,
                       in.action_mirror ? ", mirrored" : "", layer_nm ? ", over part of the body: " : "", layer_nm ? layer_nm : "",
                       int(a.animator->gesture()), double(a.animator->gesture_weight()), double(a.animator->gaze_yaw()), double(a.animator->gaze_pitch()), a.animator->gaze_mode());
        }
        // THE LIFE LAYERS (anim/life_layers.cpp, docs/animation/actions.md "Life layers"): this
        // person's posture, breathing, fidgets, the second clip chosen above - and the look.
        // WHAT IT LOOKS AT, the first that is there: the player close by; a car that drives
        // past (those outside); whoever is talked to (a table's talkers, the bar, the cashier's
        // customer); the plate or the glass; the player a little further off. How much of the
        // time is the weight - the head still glances away, and rests.
        const bool in_car = near_[k].car >= 0;
        const bool stays = v.act == npc::Act::None && !(in_car && near_[k].seat == 0);
        // (the wave's count: per body, cleared when somebody new has it, and told to the animator
        //  EVERY frame - a frame without it read as a new wave when it came back)
        static bool seen[kNpcBodies] = {};
        static uint32_t waves[kNpcBodies] = {};
        const size_t bi = size_t(body_of[k]);
        if (a.fresh_pose) { seen[bi] = true; waves[bi] = 0; }      // (not at the moment the body appears)
        // (NO WAVES, 2026-12-07: the owner found the one-armed wave "super bad". The count stays at 0, so the
        //  animator never starts the Wave gesture: not to the player, not on leaving the bar's groups.)
        (void)bc_leave[k];
        in.gesture = anim::Gesture::None;      // (was Wave: "NO WAVES" above)
        in.gesture_seq = waves[bi];
        if (!kNoLife && !run) {
            in.individuality = 1.0f;
            in.life_on_clip = stays;
        // (2026-12-03, car_hits.cpp npc_bumped: touched by a car that creeps - a flinch, and the push where it touched)
        a.hit_age += dt;
        {
            const float sy = std::sin(v.yaw), cy = std::cos(v.yaw);
            auto to_model = [&](glm::vec3 w) { return glm::vec3(w.x * cy + w.z * sy, w.y, -(w.x * sy - w.z * cy)); };
            in.hit_seq = a.hit_seq; in.impact_seq = a.hit_seq;
            if (a.hit_seq && a.hit_age < 0.6f) {
                in.hit_power = a.hit_power; in.hit_dir = to_model(a.hit_dir);
                in.impact_point = to_model(a.hit_pos - v.pos); in.impact_dir = in.hit_dir; in.impact_power = a.hit_power;
            }
        }
            in.fidgets = (stays && !in_car) ? fidgets : 0.0f;
            in.fidget_arms = in.action_mirror ? uint8_t(((free_hands & 1) << 1) | ((free_hands & 2) >> 1)) : free_hands;
            if (layer_nm && stays && !in_car) {
                in.layer_clip = rtm0.find_clip(layer_nm);
                in.layer_mask = layer_mask;
                in.layer_rate = who.rate;
                if (bc_calm_arms && in.layer_clip >= 0) {
                    // (on the caller's clock - the animator's own lets the layer go for a moment at each wrap, and the arms
                    //  would swing out to the talking loop's there)
                    const float ld = std::max(rtm0.clip(in.layer_clip).duration, 0.1f);
                    in.layer_weight = talkcalm::kTalkArmsCalm;
                    // (2026-12-10, agent "left": BACK AND FORTH, not round. On the caller's clock the animator does not fade the
                    //  layer at a wrap (clip_layer: `timed`), and grp_listen is not made to loop - at every wrap the listening
                    //  loop's arms jumped from its last frame to its first at half weight: the talker's elbow 25 - 50 degrees in a
                    //  frame or two, every loop of the layer (~4.6 s / rate), whatever the talking clip under it; with a glass in
                    //  the hand the jump came through the collarbone (the hold layer turns the arm from the parent's turn). Played
                    //  forward and then backward the layer's place never jumps. VIBE_TALK_LAYER_WRAP=1: as before, to compare)
                    static const bool kWrap = std::getenv("VIBE_TALK_LAYER_WRAP") != nullptr;      // VIBE_TALK_LAYER_WRAP=1: the bar group talker's calm arm layer wraps from its end to its start (as before 2026-12-10, to compare)
                    const double x = life_now * double(who.rate) + double(who.phase) * double(ld);
                    in.layer_time = kWrap ? float(std::fmod(x, double(ld))) : float(looptime::back_and_forth(x, double(ld)));      // (engine/loop_time.h)
                }
            }
        }
        if (!kNoLife && stays && !run) {
            const bool sits = v.pose == npc::Pose::Sit || in_car;
            const bool outside = !sits && v.pose != npc::Pose::Work;
            const glm::vec3 head = in_car ? rf.eye : v.pos + glm::vec3(0.0f, sits ? 0.62f : 1.62f, 0.0f);
            glm::vec3 at(0.0f); float wt = 0.0f; uint32_t what = 0;
            const float dp = glm::distance(head, cam);
            if (dp < (sits ? 3.5f : 4.5f)) { at = cam; wt = 1.6f; what = 1; }
            if (v.style == npc::kStyleGuard && !sits && dp < 25.0f) { at = cam; wt = 3.0f; what = 1; }      // (a guard watches the player who comes near: ARMED GUARDS)
            // The pavilion's and the pad's people. At a desk: the screen (a hand behind the
            // keyboard, 30 cm over it) most of the time, or the neighbour talked to, all of the
            // time. Standing: what is pointed at, mostly; what is looked at - the rocket, the
            // hall below - all of the time (and the trunk goes back with a look that goes up);
            // whoever stands nearest in the group that talks.
            const bool stands_here = v.pose == npc::Pose::Stand && !in_car;
            if (wt == 0.0f && at_desk) {
                if (desk_do == 3 && desk_peer >= 0 && size_t(desk_peer) < npc_views_.size()) { at = npc_views_[size_t(desk_peer)].pos + glm::vec3(0.0f, 0.62f, 0.0f); wt = 4.0f; what = 200u + uint32_t(desk_peer); }
                else if (desk_do != 2) { at = v.aim + fwd * 0.33f + glm::vec3(0.0f, 0.30f, 0.0f); wt = 3.2f; what = 3; }
            }
            if (wt == 0.0f && stands_here && v.style == 5) { at = v.aim; wt = 3.0f; what = 4; }
            if (wt == 0.0f && stands_here && v.style == 7) {
                at = v.aim; wt = 4.0f; what = 5;
                const glm::vec3 d = at - head;
                in.aim_pitch += 0.45f * glm::clamp(std::atan2(d.y, std::max(glm::length(glm::vec2(d.x, d.z)), 0.5f)), -0.3f, 0.9f);
            }
            if (wt == 0.0f && stands_here && v.style == 6) {
                float bd = 2.8f;
                for (const npc::View& o : npc_views_) {
                    if (o.kind != npc::Kind::Person || o.hidden || o.id == v.id) continue;
                    const float d = glm::distance(o.pos, v.pos);
                    if (d < bd) { bd = d; at = o.pos + glm::vec3(0.0f, o.pose == npc::Pose::Sit ? 0.62f : 1.62f, 0.0f); wt = 2.6f; what = 200u + o.id; }
                }
            }
            if (wt == 0.0f && (outside || v.style == 2) && !in_car) {
                // (a car going by: the nearest that moves)
                float bd = 28.0f;
                for (const npc::View& c : npc_views_) {
                    if (c.kind != npc::Kind::Car || c.pose != npc::Pose::Drive || std::abs(c.speed) < 2.0f) continue;
                    const float d = glm::distance(c.pos, v.pos);
                    if (d < bd) { bd = d; at = c.pos + glm::vec3(0.0f, 1.0f, 0.0f); wt = v.pose == npc::Pose::Walk ? 0.8f : 1.3f; what = 100u + c.id; }
                }
                if (v.pose == npc::Pose::Work) wt *= 0.4f;         // (somebody at a pump has the nozzle to mind)
            }
            const bool talks = (v.pose == npc::Pose::Sit && (v.style == 3 || v.style == 1)) || (v.pose == npc::Pose::Work && v.style == 1);
            if (wt == 0.0f && talks && !in_car) {
                // (whoever is nearest: across the table, on the next stool, in front of the counter)
                float bd = v.pose == npc::Pose::Work ? 3.5f : v.style == 1 ? 1.9f : 2.6f;
                for (const npc::View& o : npc_views_) {
                    if (o.kind != npc::Kind::Person || o.hidden || o.id == v.id) continue;
                    const float d = glm::distance(o.pos, v.pos);
                    if (d < bd) { bd = d; at = o.pos + glm::vec3(0.0f, o.pose == npc::Pose::Sit ? 0.62f : 1.62f, 0.0f); wt = v.style == 1 && v.pose == npc::Pose::Sit ? 1.4f : 2.5f; what = 200u + o.id; }
                }
            }
            if (wt == 0.0f && v.pose == npc::Pose::Sit && (v.style == 1 || v.style == 2) && !in_car) {
                // (the plate on the table, the glass on the counter: in front of the seat, 30 cm over it)
                at = v.pos + fwd * 0.42f + glm::vec3(0.0f, 0.30f, 0.0f); wt = v.style == 2 ? 1.6f : 0.8f; what = 2;
            }
            if (wt == 0.0f && dp < 9.0f) { at = cam; wt = 1.0f; what = 1; }
            // THE HEAD LEADS THE TURN (2026-12-11; npc/walk_ahead.h): somebody on his planned way whose way bends within the
            // next second looks where he will be a second on - before the body turns (the gaze's own spring brings the head
            // round over about half a second). Over a glance at the player or a passing car; not over a guard's watch or a talk.
            if (v.pose == npc::Pose::Walk && wt < 2.0f && !in_car) {
                npc::WalkAhead wa; npc::WalkStop ws;
                if (npc_->walk_ahead(v.id, wa, &ws) && wa.n >= 5) {
                    const glm::vec2 to = wa.pos[4] - glm::vec2(v.pos.x, v.pos.z);
                    const float tl = glm::length(to);
                    const glm::vec2 f(std::sin(v.yaw), -std::cos(v.yaw));
                    if (tl > 0.5f && glm::dot(to / tl, f) < std::cos(0.30f)) {
                        at = glm::vec3(wa.pos[4].x, v.pos.y + 1.45f, wa.pos[4].y); wt = 4.0f; what = 40;
                    }
                }
            }
            if (wt > 0.0f) {
                in.has_look_at = true;
                in.look_at = glm::vec3(glm::inverse(rf.model) * glm::vec4(at, 1.0f));
                in.look_weight = wt;
                in.look_id = what;
            }
            // A WAVE: somebody on foot who sees the player come close lifts a hand - once, and
            // not everybody (the more curious half). `seen`: was the player near last frame.
            const glm::vec3 to_cam = cam - head;
            const bool near_now = outside && dp < 6.0f && glm::dot(glm::vec2(to_cam.x, to_cam.z), glm::vec2(fwd.x, fwd.z)) > 0.35f * dp;
            (void)free_hands;      // (the wave at the player is gone - see "NO WAVES" above)
            if (near_now) seen[bi] = true; else if (dp > 9.0f) seen[bi] = false;
            // (VIBE_NPC_GESTURE=<n>: everybody does gesture n - 1 a hand to the head, 2 to the neck,
            //  3 a look at the wrist, 4 a shift of weight, 5 a wave - every five seconds: to see them)
            // An arm that points (style 5: every six seconds or so, at what `aim` is), a hand
            // that talks (style 6, and at a desk turned to the neighbour: each at moments of his
            // own, so that in a group now one talks and now another).
            if (stands_here && v.style == 5) {
                in.gesture = anim::Gesture::Point; in.gesture_seq = 1000u + uint32_t((life_now + double(a.id) * 1.7) / 6.5);
                in.gesture_at = glm::vec3(glm::inverse(rf.model) * glm::vec4(v.aim, 1.0f));
            } else if ((stands_here && v.style == 6) || (at_desk && desk_do == 3)) {
                in.gesture = anim::Gesture::Talk; in.gesture_seq = 2000u + uint32_t((life_now + double(a.id) * 2.9) / (talkcalm::off() ? 7.0 + double(a.id % 4u) : talkcalm::kHandEvery + talkcalm::kHandSpread * double(a.id % 4u) / 3.0));
                if (!talkcalm::off()) { const talkcalm::GestureStyle gs = talkcalm::line_gesture(talkcalm::kTalk); in.gesture_amp = gs.amp; in.gesture_rate = gs.rate; in.gesture_blend = gs.blend; }      // (calm talk)
                if (at_desk) in.fidget_arms = 2;                 // (the right hand: the left is on the mouse)
            }
            if (kGesture > 0) { in.gesture = anim::Gesture(kGesture); in.gesture_seq = uint32_t(life_now / 5.0 + double(a.id) * 0.37); }
        } else if (near_[k].d < 7.0f && !a.seated && !run && !loop_seat && v.act == npc::Act::None) {
            // (the soldiers on their run, and with VIBE_NPC_NO_LIFE everybody: somebody near looks at the player)
            in.has_look_at = true; in.look_at = glm::vec3(glm::inverse(rf.model) * glm::vec4(cam, 1.0f));
        }
        // VIBE_TEST_LOOK_CAM=1: everybody near keeps looking at the camera (eye and face captures)
        if (static const bool kLookCam = std::getenv("VIBE_TEST_LOOK_CAM") != nullptr; kLookCam && near_[k].d < 12.0f) {
            in.has_look_at = true; in.look_at = glm::vec3(glm::inverse(rf.model) * glm::vec4(cam, 1.0f));
            in.look_weight = 50.0f; in.look_id = 1;
        }
        if (dances) {
            // (the hands: wherever they are not holding a glass; palms down on the decks, forward when they are up)
            in.crouch = std::max(in.crouch, dnc.dip);
            in.aim_yaw = dnc.twist;
            for (int hs = 0; hs < 2; ++hs) {
                if (in.hold_hands & (1 << hs)) continue;
                in.hold_grip[hs] = glm::vec3(dnc.hand[hs][0], dnc.hand[hs][1], dnc.hand[hs][2]);
                const bool up = dnc.hand[hs][1] > 1.5f;
                in.hold_fingers[hs] = up ? glm::normalize(glm::vec3(0.0f, 1.0f, -0.15f)) : v.style == 14 ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::normalize(glm::vec3(hs ? -0.25f : 0.25f, 0.35f, -1.0f));
                in.hold_palm[hs] = up ? glm::vec3(0.0f, 0.0f, -1.0f) : v.style == 14 ? glm::vec3(0.0f, -1.0f, 0.0f) : glm::vec3(hs ? -1.0f : 1.0f, 0.0f, 0.0f);
                in.hold_curl[hs] = dnc.curl;
            }
            in.hold_hands = 3; in.hold_halflife = 0.06f;
            in.fidgets = 0.0f; in.fidget_arms = 0; in.gesture = anim::Gesture::None;
            in.has_look_at = true; in.look_at = glm::vec3(0.0f, 1.66f - dnc.nod, -2.0f); in.look_weight = 6.0f; in.look_id = 13;
        }
        // THE BAR'S CROWD, the group's hands and eyes: the talker's and the listeners' arms are their clips' (no talking
        // hand of the life layers, few fidgets); everybody looks at whom bar_crowd.h says - the listeners at the talker,
        // the talker round them; a handshake: both right hands to the middle between the two, a few pumps; a hug: the
        // free arms round the other's back (a glass stays in its hand: a one-armed hug).
        if (bc_role[k].doing != barcrowd::Doing::Alone && !a.seated) {
            const barcrowd::Role& R = bc_role[k];
            in.gesture = anim::Gesture::None;      // (no wave to who leaves the group: "NO WAVES" above)
            in.fidgets = std::min(in.fidgets, 0.2f);
            if (R.look >= 0) {
                const glm::vec3 o = npc_views_[size_t(near_[size_t(R.look)].view)].pos + glm::vec3(0.0f, 1.62f, 0.0f);
                in.has_look_at = true; in.look_at = glm::vec3(glm::inverse(rf.model) * glm::vec4(o, 1.0f));
                in.look_weight = R.doing == barcrowd::Doing::Talk ? 3.0f : 4.5f; in.look_id = 30000u + uint32_t(near_[size_t(R.look)].id & 0xFFFFu);
                const glm::vec3 p = glm::vec3(glm::inverse(rf.model) * glm::vec4(npc_views_[size_t(near_[size_t(R.look)].view)].pos, 1.0f));
                if (R.doing == barcrowd::Doing::Handshake && !(in.hold_hands & 2)) {
                    const float env = glm::smoothstep(0.35f, 0.8f, R.t) * (1.0f - glm::smoothstep(2.3f, 2.8f, R.t));
                    if (env > 0.02f) {
                        const float pump = R.t > 0.8f && R.t < 2.3f ? 0.035f * std::sin((R.t - 0.8f) * 6.2831853f * 2.2f) : 0.0f;
                        glm::vec3 mid(0.5f * p.x, 1.0f + pump, 0.5f * p.z);
                        const float L = glm::length(glm::vec2(mid.x, mid.z));
                        if (L > 0.55f) { mid.x *= 0.55f / L; mid.z *= 0.55f / L; }
                        in.hold_hands |= 2;
                        in.hold_grip[1] = mid;
                        in.hold_fingers[1] = glm::normalize(glm::vec3(-0.25f, 0.0f, -1.0f));
                        in.hold_palm[1] = glm::vec3(-1.0f, 0.0f, 0.0f);
                        in.hold_curl[1] = 0.6f;
                        in.hold_halflife = 0.16f;
                    }
                }
                if (R.doing == barcrowd::Doing::Hug) {
                    const float env = hug_env(R.t);
                    if (env > 0.35f) {
                        // (he has stepped in too: the other's back, 12 cm beyond his middle, as seen from here)
                        const glm::vec2 d(p.x, p.z);
                        const float L = std::max(glm::length(d), 0.3f);
                        const glm::vec2 f = d / L, r(-f.y, f.x);          // (r: to this one's right, in the ground plane)
                        const float gap = std::max(L - 2.0f * std::clamp((L - 0.42f) * 0.5f, 0.0f, 0.55f), 0.3f);
                        const glm::vec2 back = f * (gap + 0.10f);
                        const glm::vec3 gl(back.x - r.x * 0.13f, 1.30f, back.y - r.y * 0.13f), gr(back.x + r.x * 0.13f, 1.12f, back.y + r.y * 0.13f);
                        for (int hs = 0; hs < 2; ++hs) {
                            if (in.hold_hands & (1 << hs)) continue;
                            in.hold_hands |= uint8_t(1 << hs);
                            in.hold_grip[hs] = hs ? gr : gl;
                            in.hold_fingers[hs] = glm::normalize(glm::vec3(hs ? -r.x : r.x, 0.0f, hs ? -r.y : r.y));
                            in.hold_palm[hs] = glm::normalize(glm::vec3(-f.x, 0.0f, -f.y));
                            in.hold_curl[hs] = 0.35f;
                        }
                        in.hold_halflife = 0.2f;
                    }
                }
            }
        }
        // TALKED TO (people/talk.cpp): eyes on the player (a nod, a laugh move where she looks), the gesture of the line,
        // the right hand out to the counter as the drink goes down
        if (tp) {
            const glm::mat4 inv = glm::inverse(rf.model);
            in.has_look_at = true; in.look_at = glm::vec3(inv * glm::vec4(tp->look, 1.0f));
            in.look_weight = tp->look_w; in.look_id = tp->look_id;
            in.gesture = anim::Gesture(std::clamp(tp->gesture, 0, int(anim::Gesture::Count) - 1)); in.gesture_seq = tp->gesture_seq;
            in.gesture_amp = tp->gesture_amp; in.gesture_rate = tp->gesture_rate; in.gesture_blend = tp->gesture_blend;
            in.gesture_at = glm::vec3(inv * glm::vec4(tp->point_at, 1.0f));
            in.fidgets = 0.0f;
            if (tp->reach && !(in.hold_hands & 2)) {
                in.hold_hands |= 2;
                in.hold_grip[1] = glm::vec3(inv * glm::vec4(tp->reach_at, 1.0f));
                in.hold_fingers[1] = glm::normalize(glm::vec3(-0.15f, -0.25f, -1.0f));
                in.hold_palm[1] = glm::vec3(-1.0f, 0.0f, 0.0f);
                in.hold_curl[1] = 0.55f;
                in.hold_halflife = 0.18f;
            }
            // THE BARTENDER'S HANDS ON THE COUNTER while she talks in the plain stand (2026-12-08: they hung in front of
            // her belly): the palms flat on the top, 0.10 m past its inner edge (her spot's aim: beach.nav), 0.40 m apart;
            // a gesture of the line, the glass in her hand or the hand put out take them off.
            // (CALM TALK, 2026-12-08 - engine/talk_calm.h: a line's gesture no longer takes the hands off the top; the right
            //  hand turns (about 55 degrees, the palm toward her other hand) and lifts a few centimetres toward the player - to the side for "over there" - and lies down
            //  again, over 4 s: talk.cpp hand_env. VIBE_NO_CALM_TALK=1: the gesture takes them off, as before.)
            const bool calm_hands = !talkcalm::off();
            if (v.style == 12 && !tp->clip && (tp->gesture == 0 || calm_hands)) {
                const glm::vec3 e = glm::vec3(inv * glm::vec4(v.aim, 1.0f));
                if (-e.z > 0.1f && -e.z < 0.6f && e.y > 0.8f && e.y < 1.3f) {
                    const float pt = tp->gesture == int(anim::Gesture::Point) ? 1.0f : 0.0f;
                    for (int hs = 0; hs < 2; ++hs) {
                        if ((in.hold_hands & (1 << hs)) || (hs == 1 && (tp->cup || tp->reach))) continue;
                        const float sx = hs ? 1.0f : -1.0f;
                        const float lift = hs == 1 && calm_hands && tp->gesture != 0 ? std::clamp(tp->hand_env, 0.0f, 1.0f) : 0.0f;
                        in.hold_hands |= uint8_t(1 << hs);
                        in.hold_grip[hs] = glm::vec3(0.20f * sx + 0.07f * pt * lift, e.y + 0.025f + 0.06f * lift, e.z - 0.10f - 0.05f * lift);
                        in.hold_fingers[hs] = glm::normalize(glm::vec3(-0.35f * sx + 0.7f * pt * lift, 0.25f * lift, -1.0f));
                        in.hold_palm[hs] = glm::normalize(glm::mix(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(-0.8f, -0.55f, -0.15f), lift));
                        in.hold_curl[hs] = 0.15f + 0.15f * lift;
                        if (hs == 1 && calm_hands && (tp->gesture == int(anim::Gesture::Talk) || pt > 0.0f)) in.gesture = anim::Gesture::None;      // (the arm stays the hold's; a shrug is the weight)
                    }
                    in.hold_halflife = 0.25f;
                }
            }
        }
        in.teleported = a.fresh_pose && !a.seated;
        in.lod = a.lod;
        // the face's expression (kEmotions above): near enough to be seen (40 m), else none
        if (near_[k].d < 40.0f) {
            const int emo = tp ? std::clamp(tp->emotion, 0, kEmotionN - 1) : npc_emotion(v, a.id, double(frame_number_) / 60.0, near_[k].d < 6.0f);
            face_toward(a, kEmotions[emo], std::max(dt, 1e-3f));
            in.face_jaw = std::max(a.face[5], 0.0f); in.face_brow = a.face[6]; in.face_lid = a.face[7];
            // (a face among the nearest full-detail ones: jaw, brows and lids are its face shapes - people/face_morph.cpp;
            //  a spoken line's jaw and brows stay on the bones)
            if (face_morph_drives(a.id)) { in.face_jaw = 0.0f; in.face_brow = 0.0f; in.face_lid = 0.0f; }
            if (tp) {      // (speaking: the jaw and the lips' width follow the line's letters - game/dialog.h mouth_at; the brows lift on it)
                in.face_jaw += tp->jaw; in.face_brow += tp->brow;
                a.face_pack = face_pack_of(a.face[0], std::clamp(a.face[1] + tp->wide, -1.0f, 1.0f), a.face[2], a.face[3], a.face[4]);
            }
        } else a.face_pack = 0.0f;
        const bool skip = a.lod == 2 && !a.fresh_pose && !a.die && a.skipped == 0 && (frame_number_ & 1u) && !a.pose_rows.empty();
        if (skip) { a.skipped = 1; a.skip_dt = dt; }
        else { in.dt = dt + a.skip_dt; a.skipped = 0; a.skip_dt = 0.0f; if (a.lod >= 3) a.pose_rows.clear(); }
        // THE FRAME MOVED (2026-12-02; anim CharacterAnimationInput::frame_shift). The model is placed by what the
        // person does: where the feet are while sitting down or getting up, the seat (lowered by its height for a
        // seat's clip) once seated, the car's seat. When that changes, the animator is told how the frame moved, so
        // the body shown stays where it was and blends from there - the hips had jumped 0.4 - 1.3 m in a frame as
        // somebody sat down or began to get up (VIBE_LOG_NPC_ANIM). Measured from the last frame it was posed in.
        {
            static glm::mat4 posed_model[kNpcBodies];
            static uint32_t fkey[kNpcBodies], fkey_of[kNpcBodies] = {};
            static bool fpending[kNpcBodies];
            const size_t fb = size_t(body_of[k]);
            const uint32_t key = uint32_t(v.act) | (v.pose == npc::Pose::Sit ? 16u : 0u) | (loop_seat ? 32u : 0u) | (a.seated ? 64u : 0u) | (at_desk ? 128u : 0u) | (near_[k].car >= 0 ? 256u : 0u);
            if (a.fresh_pose || fkey_of[fb] != a.id) { fkey_of[fb] = a.id; fkey[fb] = key; fpending[fb] = false; }
            else if (key != fkey[fb]) { fkey[fb] = key; fpending[fb] = true; }
            static const bool kNoShift = std::getenv("VIBE_NPC_NO_FRAME_SHIFT") != nullptr;      // (to compare)
            if (!skip) {
                if (fpending[fb] && !a.fresh_pose && !kNoShift) { in.frame_shift_on = true; in.frame_shift = glm::inverse(rf.model) * posed_model[fb]; }
                fpending[fb] = false;
                posed_model[fb] = rf.model;
            }
        }
        // THE LIMB GUARD (people/limb_guard.cpp, people/limb_world.h): no limb inside the body or inside what it sits at or
        // in - this place's stool, counter, table, desk, sunbed or car seat, as simple boxes where the place has them
        anim::limb::World lw;
        lw.weight = a.lod < 3 ? limb_guard_weight(glm::vec3(rf.model[3]) + glm::vec3(0.0f, 0.9f, 0.0f)) : 0.0f;
        if (a.lod < 3 && (a.seated || in.action_warp)) lw.drawn = people_look(a.person, a.dress).height;      // (on a seat: the drawn hips on it - build_fit.h seat_shift)
        if (lw.weight > 0.0f) {
            const PersonLook L = people_look(a.person, a.dress);
            limbworld::Into to{ glm::inverse(rf.model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width))) };
            const glm::vec3 up(0.0f, 1.0f, 0.0f), right(std::cos(v.yaw), 0.0f, std::sin(v.yaw));
            namespace lb = anim::limb;
            if (in.held == anim::HeldItem::Rifle || in.held == anim::HeldItem::Tablet) lw.skip_arms = 3;     // (the hands on what they hold)
            lw.skip_arms |= in.hold_hands;
            lw.free_feet = a.seated || v.pose == npc::Pose::Sit;
            if (near_[k].car >= 0) {
                glm::mat4 hip, other; glm::vec3 hl, hr; float legs = 0.0f;
                anim::CharacterAnimationInput::SeatExtras more;
                if (npc_car_seat(near_[k].car, near_[k].seat, hip, hl, hr, legs, &more)) {
                    // (the door is on the side away from the other front seat)
                    float side = 0.0f;
                    if (npc_car_seat(near_[k].car, near_[k].seat == 1 ? 0 : 1, other, hl, hr, legs))
                        side = glm::dot(glm::vec3(hip[3]) - glm::vec3(other[3]), glm::vec3(hip[0])) >= 0.0f ? 1.0f : -1.0f;
                    limbworld::car_seat(lw, to, hip, side, &more);
                }
            } else if (loop_seat && v.style == 1) {
                // a bar stool (npc.h kSeatHeightCm: 0.75 m; 0.19 m round): its seat and its post - feet tucked back on its ring
                // are fine, a shin through the post is not; the counter's top and its front panel 0.22 m in under it (the knees
                // go under the overhang); `aim` is the counter's near edge at its top
                // (2026-12-10, agent "guns2": the seat's own disc is no longer a thing the LEGS are pushed out of. The hips are put 10 cm
                //  over the seat's top, so the thighs - 8 - 9 cm thick, more in trousers - lie IN that disc by a centimetre or
                //  two wherever they cross it, and the guard sent them out of it the short way: forward and down, the legs
                //  hanging straight in front of the stool, the body "standing at the counter" (the owner's tour: a diner guest
                //  "stands hunched ... no stool", a beach bar guest's "legs hang straight"). A seat holds the thighs; the post stays.)
                to.box(lw, v.pos - up * 0.42f, glm::vec3(0.04f, 0.33f, 0.04f), right, up, -fwd, lb::kLegs);
                if (in.rest_hands) {
                    const glm::vec3 e = v.aim;
                    const float floor = v.pos.y - float(npc::kSeatHeightCm[1]) * 0.01f, top = e.y;
                    to.box(lw, e + fwd * 0.30f - up * 0.03f, glm::vec3(1.2f, 0.03f, 0.30f), right, up, -fwd, lb::kArms | lb::kLegs | lb::kTop);      // (kTop: hands only come UP out of a top - anim/limb_guard.h)
                    const float ph = std::max(top - 0.06f - floor, 0.1f) * 0.5f;
                    to.box(lw, glm::vec3(e.x, floor + ph, e.z) + fwd * 0.42f, glm::vec3(1.2f, ph, 0.20f), right, up, -fwd, lb::kArms | lb::kLegs);
                }
            } else if (loop_seat && (v.style == 2 || v.style == 3)) {
                // at a table: the places do not say where its edge is - a diner's table (0.75 m high, its near edge a
                // forearm in front of the seat: 0.32 m) is taken; only its top (the hands, the knees under it)
                to.box(lw, v.pos - up * 0.11f, glm::vec3(0.19f, 0.025f, 0.19f), right, up, -fwd, lb::kLegs);      // (the chair's seat - 6 cm lower since guns2: the thighs lie ON a seat, they are not pushed out of its top)
                to.box(lw, v.pos + fwd * 0.67f + up * 0.275f, glm::vec3(0.6f, 0.025f, 0.35f), right, up, -fwd, lb::kArms | lb::kLegs | lb::kTop);
            } else if (at_desk) {
                // the desk under the keyboard (`aim`: the middle of its top), its edge a hand in front of it
                to.box(lw, v.aim + fwd * 0.20f - up * 0.04f, glm::vec3(0.7f, 0.025f, 0.35f), right, up, -fwd, lb::kArms | lb::kLegs | lb::kTop);
            } else if (v.pose == npc::Pose::Sit && (v.style == 5 || v.style == 6) && !loop_seat) {
                // lying: a towel on the ground, or a sunbed's mattress (flat to the feet, the back raised 32 degrees from
                // its hinge 0.22 m behind the seat point - make_beach.py sunbed); they carry the body
                lying::boxes(lw, to, v.pos, fwd, right, v.style == 6);
                // (the hands at rest come down onto this body's own belly / the bed: anim/limb_guard.h World::settle)
                lw.settle = lying_settle; lw.down = glm::normalize(glm::mat3(to.Mi) * glm::vec3(0.0f, -1.0f, 0.0f));
            } else if (v.style == 12 && v.pose != npc::Pose::Sit) {
                // the beach bar's keeper at her work (wk_mix, wk_slice: made without a counter - her wrists dipped 1 - 4 cm
                // into its top; 2026-12-09): the counter's top from its inner edge (her spot's aim, beach.nav) on, as a top
                // (2026-12-10, agent "left": the counter as a BLOCK 0.30 m deep under its top, not a 6 cm board. Measured with the
                //  drawn joints (VIBE_LOG_BAR_HANDS "drawn wrists"): on her own body the clips' wrists come to 0.95 - 1.03 m at
                //  0.21 - 0.29 m in front of her - at the edge, 5 - 13 cm under the 1.08 m top; the board's underside is at 1.02, so
                //  the guard took those as "under the table" (kTopFull .. kTopNone) and let them be: the hands in the counter's
                //  front. As a block, a hand past the edge and under the top comes UP onto it (kTop); a hand that hangs at her
                //  side or works in front of the edge is not in it)
                const float ahead = glm::dot(v.aim - v.pos, fwd), over = v.aim.y - v.pos.y;
                static const bool kBoard = std::getenv("VIBE_BAR_COUNTER_BOARD") != nullptr;      // VIBE_BAR_COUNTER_BOARD=1: the bar keeper's counter is a 6 cm board for the limb guard, as before 2026-12-10 (to compare)
                const float half_h = kBoard ? 0.03f : 0.15f;
                if (ahead > 0.1f && ahead < 0.6f && over > 0.8f && over < 1.3f)
                    to.box(lw, v.aim + fwd * 0.30f - up * half_h, glm::vec3(1.2f, half_h, 0.30f), right, up, -fwd, lb::kArms | lb::kTop);
            } else if (loop_seat || (a.seated && !at_desk)) {
                to.box(lw, v.pos - up * 0.11f, glm::vec3(0.19f, 0.025f, 0.19f), right, up, -fwd, lb::kLegs);     // (a chair's seat, under the thighs - 6 cm lower since guns2, as at a table)
            }
        }
        posed.push_back({ &a, in, rf, skip, near_[k].view, near_[k].car < 0, lw });
    }
    // ---- posed on the job threads, eight at a time (pose_update_all's probes are that many)
    for (size_t i0 = 0; i0 < posed.size(); i0 += 8) {
        PoseJob jobs[8];
        int nj = 0;
        for (size_t i = i0; i < std::min(posed.size(), i0 + 8); ++i) if (!posed[i].skip) jobs[nj++] = { posed[i].a->animator.get(), &posed[i].in };
        if (nj) { CPU_SCOPE("+np-anim"); pose_update_all(jobs, nj); }
    }
    CPU_SCOPE("+np-finish");      // (the poses made into palettes: the fit, the limb guard, sway, faces - to the end of the function)
    for (Posed& r : posed) {
        MpAvatar& a = *r.a;
        if (r.skip) a.palette = body_push_rows(a.pose_rows);
        else {
            // (SWAY - people/sway_people.cpp: whose pose this is, so that loose cloth and long hair swing on the people near the eye)
            SwayCtx sway_c;
            if (a.lod < 3 && sway_ctx(a.id, a.build, a.person, a.dress, r.rf.model, r.in.dt, a.lod == 0 && !a.die, sway_c)) sway_pending_ = &sway_c;
            {
                // VIBE_LOG_LYING=1: who lies on a sunbed or a towel near the eye, every 300 frames - the body, and (body_push_pose) its elbows and wrists after each step
                glm::mat4 bedm(1.0f);
                const npc::View* lv = r.view >= 0 && size_t(r.view) < npc_views_.size() ? &npc_views_[size_t(r.view)] : nullptr;
                static const bool kLy = std::getenv("VIBE_LOG_LYING") != nullptr;      // VIBE_LOG_LYING=1: who lies on a sunbed or a towel near the eye, every 300 frames - the elbows and wrists after each step of the drawn pose, in the bed's frame (right, up, toward the feet)
                // (2026-12-10, guns3: and who sits on a stool or a chair - styles 1 - 3 - with the clip played and the legs)
                if (kLy && lv && lv->pose == npc::Pose::Sit && (lv->style == 5 || lv->style == 6 || (lv->style >= 1 && lv->style <= 3)) && a.lod <= 1 && frame_number_ % 300 == 0) {
                    if (lv->style <= 3)
                        log::infof("[lying] seat: body %u style %d clip %s warp %d full %d seated %d act %d", a.id, int(lv->style), r.in.action_clip >= 0 ? anim_set_.runtime->clip(r.in.action_clip).name.c_str() : "-",
                                   int(r.in.action_warp), int(r.in.action_warp_full), int(r.in.seated), int(lv->act));
                    const PersonLook L = people_look(a.person, a.dress);
                    const glm::vec3 rt(std::cos(lv->yaw), 0.0f, std::sin(lv->yaw)), fw(std::sin(lv->yaw), 0.0f, -std::cos(lv->yaw));
                    const glm::mat4 bed(glm::vec4(rt, 0.0f), glm::vec4(0, 1, 0, 0), glm::vec4(fw, 0.0f), glm::vec4(lv->pos, 1.0f));
                    bedm = glm::inverse(bed) * r.rf.model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
                    t_lying_log = &bedm;
                    log::infof("[lying] body %u id %d style %d build %d mh %d female %d height %.3f width %.3f belly %d hold_hands %d held %d seated %d guard weight %.2f shapes %d frame %llu", a.id, int(lv->id), int(lv->style), a.build, int(L.mh), int(L.female),
                               double(L.height), double(L.width), int((lv->id % 3u) != 0u), int(r.in.hold_hands), int(r.in.held), int(r.in.seated), double(r.lw.weight), r.lw.n, static_cast<unsigned long long>(frame_number_));
                }
                pose_finish(*a.animator, r.in, a.lod >= 3 ? nullptr : &a.palette, &a.pose_rows, a.build, &r.lw);
                t_lying_log = nullptr;
            }
            sway_pending_ = nullptr;
            // VIBE_LOG_TABLE_HANDS=1: who sits or stands at a top (a table, a counter, a desk) near the eye - the largest move of a DRAWN wrist in one frame (after the build's
            // fit, the limb guard and the joint limits: body_push_pose), every 300 frames. A snap shows as centimetres.
            if (static const bool lth = std::getenv("VIBE_LOG_TABLE_HANDS") != nullptr; lth && a.lod <= 1 && a.palette >= 0 && [&] {      // (who has a top before him: a table, a counter, a desk; the bar's keeper and who rests his hands also with the guard off)
                    for (int i = 0; i < r.lw.n; ++i) if (r.lw.touch[i] & anim::limb::kTop) return true;
                    return r.in.rest_hands != 0 || (r.view >= 0 && size_t(r.view) < npc_views_.size() && npc_views_[size_t(r.view)].style == 12); }()) {
                struct Seen { glm::vec3 w[2]{}; float worst = 0.0f, sum = 0.0f; int n = 0; uint64_t frame = 0; };
                static std::map<uint32_t, Seen> seen;
                static const int kH[2] = { body_bone("LeftHand"), body_bone("RightHand") };
                Seen& t = seen[a.id];
                if (kH[0] >= 0 && kH[1] >= 0 && size_t(std::max(kH[0], kH[1])) < body_Pb_.size()) {
                    for (int s = 0; s < 2; ++s) {
                        const glm::vec3 w = body_Pb_[size_t(kH[s])];
                        if (t.frame + 1 == frame_number_) { const float d = glm::distance(w, t.w[s]); t.worst = std::max(t.worst, d); t.sum += d; ++t.n; }
                        t.w[s] = w;
                    }
                    t.frame = frame_number_;
                    if (frame_number_ % 300 == 0 && t.n > 0) {
                        log::infof("[table-hands] body %u (style %d): the largest step of a drawn wrist %.1f cm in a frame, mean %.2f cm, over %d frames; wrists now %.2f / %.2f m over the seat's frame",
                                   a.id, r.view >= 0 && size_t(r.view) < npc_views_.size() ? int(npc_views_[size_t(r.view)].style) : -1, double(t.worst * 100.0f), double(t.sum / float(t.n) * 100.0f), t.n / 2, double(t.w[0].y), double(t.w[1].y));
                        t.worst = t.sum = 0.0f; t.n = 0;
                    }
                }
            }
            {   // (where the chest is: what is carried is held from it next frame)
                carry::Shown& sh = g_carry_shown[size_t(&a - npc_bodies_.data())];
                const int sp2 = anim_set_.runtime->rig()[anim::Role::Spine2];
                if (sp2 >= 0 && a.lod < 3 && size_t(sp2) < a.animator->model().size()) { sh.chest = glm::vec3(a.animator->model()[size_t(sp2)][3]); sh.chest_ok = true; }
                // (and where the tool is: from the hands as the clip has just put them)
                sh.tool_ok = false;
                if (sh.tool && a.lod < 3) {
                    const auto& rig = anim_set_.runtime->rig();
                    const auto& mm = a.animator->model();
                    const int hl = rig[anim::Role::LeftHand], hr = rig[anim::Role::RightHand], fl = rig[anim::Role::LeftForeArm], fr = rig[anim::Role::RightForeArm];
                    if (hl >= 0 && hr >= 0 && fl >= 0 && fr >= 0 && size_t(std::max({ hl, hr, fl, fr })) < mm.size()) {
                        auto P = [&](int j) { return glm::vec3(mm[size_t(j)][3]); };
                        auto frame_y = [](glm::vec3 o, glm::vec3 y) {
                            y = glm::normalize(y);
                            glm::vec3 x = glm::cross(y, glm::vec3(0.0f, 0.0f, 1.0f));
                            x = glm::dot(x, x) > 1e-6f ? glm::normalize(x) : glm::vec3(1.0f, 0.0f, 0.0f);
                            const glm::vec3 z = glm::cross(x, y);
                            return glm::mat4(glm::vec4(x, 0.0f), glm::vec4(y, 0.0f), glm::vec4(z, 0.0f), glm::vec4(o, 1.0f));
                        };
                        if (sh.tool == 3) {
                            // a wand in each fist, along the forearm and on past the knuckles
                            sh.T[0] = frame_y(P(hl) + glm::normalize(P(hl) - P(fl)) * 0.07f, P(hl) - P(fl));
                            sh.T[1] = frame_y(P(hr) + glm::normalize(P(hr) - P(fr)) * 0.07f, P(hr) - P(fr));
                        } else {
                            // the shaft: through both hands, the upper one near its top, down to the ground
                            glm::vec3 lo = P(hl), hi = P(hr);
                            if (lo.y > hi.y) std::swap(lo, hi);
                            glm::vec3 d = hi - lo;
                            if (glm::length(d) < 0.12f) d = glm::vec3(0.0f, 1.0f, 0.25f);
                            d = glm::normalize(d);
                            // (never flatter than 50 degrees: the capture's hands mime a shaft, often side by side)
                            d = glm::normalize(glm::vec3(d.x, std::max(d.y, 1.2f * glm::length(glm::vec2(d.x, d.z))), d.z));
                            const float down = std::min((lo.y - 0.05f) / d.y, 1.45f);
                            sh.T[0] = frame_y(lo - d * std::max(down, 0.0f), d);
                        }
                        sh.tool_ok = true;
                    }
                }
            }
            // (where the rifle is drawn: the animator's frame for it - the soldiers on the run had
            //  theirs drawn at the view, level at the eye, while the hands were elsewhere)
            a.weapon_offset = a.animator->weapon_offset();
            a.fire_offset = a.animator->weapon_fire_offset();
            // THE GUN WHERE THE DRAWN BODY'S HANDS ARE (2026-12-10, agent "guns2"; the owner's tour: every guard's rifle hung in
            // front of the body, the left hand open beside it). Two causes here, besides the arms' reach (the animator):
            //   (1) a person's body is drawn at his look's own size about the feet (people_look: height / width, 0.87 - 1.05; a
            //       MetaHuman by his eye height) - the gun was drawn at the model's size 1: at chest height the hands were up to
            //       15 cm above or under their grips;
            //   (2) the gun is drawn at view_inv x weapon_offset, the view frame being the agent's own pitch (0 on patrol)
            //       while the animator made the offset for the pitch the pose was given (the upright posture's 8 degrees):
            //       the gun was turned 8 degrees about the eye away from the hands.
            // Now the offset is made from the animator's weapon frame in MODEL space, put where the drawn body has it: the point
            // between the two grips scaled with the body, the gun itself at its own size and turn.
            if (!a.unarmed) {
                const PersonLook L = people_look(a.person, a.dress);
                const glm::mat4 Wm = a.animator->weapon_frame();
                const anim::WeaponDef& wd = a.animator->weapon;
                const glm::vec3 mid = 0.5f * (wd.grip_r + wd.grip_l);
                const glm::vec3 pm(Wm * glm::vec4(mid, 1.0f));
                glm::mat4 Ww = r.rf.model * Wm;
                Ww[3] += glm::vec4(glm::vec3(r.rf.model * glm::vec4(pm * glm::vec3(L.width, L.height, L.width), 1.0f)) - glm::vec3(Ww * glm::vec4(mid, 1.0f)), 0.0f);
                const glm::mat4 off = glm::inverse(r.rf.view_inv) * Ww;
                a.fire_offset = off * glm::inverse(a.weapon_offset) * a.fire_offset;
                a.weapon_offset = off;
            }
            // VIBE_LOG_NPC_ARMS=<metres>: somebody standing within that distance whose hands move fast
            // against the chest (over 0.6 m/s - an arm swung, a wave) says so, with what plays then: the
            // clip, the second clip, the gesture. To find what makes the arms of people who wait wave.
            // (VIBE_LOG_NPC_ANIM: the transition log - npc_anim_log.h)
            if (npc_anim_log::on() && r.person && r.view >= 0 && size_t(r.view) < npc_views_.size())
                npc_anim_log::get().body(a.id, npc_views_[size_t(r.view)], r.in, r.rf.model, *a.animator, life_now, r.in.dt);
            if (const float tr = talkarms::radius(); tr > 0.0f && !r.skip && a.lod <= 1 && r.in.dt > 1e-4f && !r.in.seated && glm::length(r.in.velocity) < 0.2f && glm::distance(glm::vec3(r.rf.model[3]), player_.position) < tr)
                talkarms::frame(a.id, *a.animator, r.in, a.fresh_pose, frame_number_, glm::vec3(r.rf.model[3]));      // VIBE_LOG_TALK_ARMS=<metres>: arm joint speeds, clip changes and gestures per minute of who stands near (people/talk_arms_log.h)
            if (static const float arms_r = std::getenv("VIBE_LOG_NPC_ARMS") ? float(std::atof(std::getenv("VIBE_LOG_NPC_ARMS"))) : 0.0f;
                arms_r > 0.0f && r.in.dt > 1e-4f && !r.in.seated && glm::length(r.in.velocity) < 0.2f && glm::distance(glm::vec3(r.rf.model[3]), player_.position) < arms_r) {
                static std::unordered_map<uint32_t, std::pair<glm::vec3, glm::vec3>> last;
                const auto& rig = a.animator->set().runtime->rig();
                const auto M = a.animator->model();
                const int ch = rig[anim::Role::Spine2], hl = rig[anim::Role::LeftHand], hr = rig[anim::Role::RightHand];
                if (ch >= 0 && hl >= 0 && hr >= 0 && size_t(std::max({ ch, hl, hr })) < M.size()) {
                    const glm::vec3 c(M[size_t(ch)][3]), l = glm::vec3(M[size_t(hl)][3]) - c, rr = glm::vec3(M[size_t(hr)][3]) - c;
                    auto it = last.find(a.id);
                    if (a.fresh_pose) it = last.end();          // (a body just given to this person: no step from the last time it was seen)
                    if (it != last.end()) {
                        const float sl = glm::distance(l, it->second.first) / r.in.dt, sr = glm::distance(rr, it->second.second) / r.in.dt;
                        if (std::max(sl, sr) > 0.6f)
                            log::infof("[npc-arms] body %u: hands %.2f / %.2f m/s, %s at %.2f s, layer clip %d (w %.2f), gesture %d (w %.2f), fidgets %.2f",
                                       a.id, double(sl), double(sr), r.in.action_clip >= 0 ? a.animator->set().runtime->clip(r.in.action_clip).name.c_str() : "the motion-matched stand",
                                       double(r.in.action_time), int(r.in.layer_clip), double(a.animator->layer_weight()), int(a.animator->gesture()), double(a.animator->gesture_weight()), double(r.in.fidgets));
                    }
                    last[a.id] = { l, rr };
                }
            }
            // VIBE_LOG_NPC_ODD=<n>: every n frames, each standing body whose arms are held out (a wrist at
            // shoulder height, 40 cm or more out from it, both sides: a T) or whose trunk is bent more than
            // 35 degrees from upright says who and what plays (2026-12-01: at the bus stop a man with his
            // arms straight out, people bent over the bench).
            if (static const int lodd = std::getenv("VIBE_LOG_NPC_ODD") ? std::max(1, std::atoi(std::getenv("VIBE_LOG_NPC_ODD"))) : 0; lodd > 0 && frame_number_ % uint64_t(lodd) == 0 && !a.seated) {
                const auto& rig = a.animator->set().runtime->rig();
                const auto M = a.animator->model();
                const int j[6] = { rig[anim::Role::LeftArm], rig[anim::Role::RightArm], rig[anim::Role::LeftHand], rig[anim::Role::RightHand], rig[anim::Role::Hips], rig[anim::Role::Neck] };
                bool ok = true; for (int q : j) ok = ok && q >= 0 && size_t(q) < M.size();
                if (ok) {
                    auto P = [&](int q) { return glm::vec3(M[size_t(q)][3]); };
                    bool out = true;
                    for (int s = 0; s < 2; ++s) { const glm::vec3 d = P(j[2 + s]) - P(j[s]); out = out && d.y > -0.32f && glm::length(glm::vec2(d.x, d.z)) > 0.36f; }
                    const glm::vec3 tr = P(j[5]) - P(j[4]);
                    const float bend = glm::degrees(std::acos(glm::clamp(tr.y / std::max(glm::length(tr), 1e-4f), -1.0f, 1.0f)));
                    if (out || bend > 35.0f) {
                        const int ag = int(a.id) - 1;
                        const npc::View* vv = (ag >= 0 && size_t(ag) < npc_views_.size()) ? &npc_views_[size_t(ag)] : nullptr;
                        const auto& rtx = *a.animator->set().runtime;
                        log::infof("[npc-odd] body %u (pose %d style %d act %d speed %.2f lod %d seated %d loop-seat %d): %s%s, trunk %.0f deg; plays %s at %.2f s%s, layer %s (w %.2f), gesture %d (w %.2f), warp %d",
                                   a.id, vv ? int(vv->pose) : -1, vv ? int(vv->style) : -1, vv ? int(vv->act) : -1, vv ? double(vv->speed) : 0.0, int(r.in.lod), int(r.in.seated), int(a.seated),
                                   out ? "ARMS OUT" : "", bend > 35.0f ? (out ? ", BENT" : "BENT") : "", double(bend),
                                   r.in.action_clip >= 0 ? rtx.clip(r.in.action_clip).name.c_str() : "the motion-matched stand/walk", double(r.in.action_time), r.in.action_mirror ? " mirrored" : "",
                                   r.in.layer_clip >= 0 ? rtx.clip(r.in.layer_clip).name.c_str() : "none", double(a.animator->layer_weight()), int(a.animator->gesture()), double(a.animator->gesture_weight()), int(r.in.action_warp));
                        log::infof("[npc-odd]   body %u: the animator is in %s, its clip %s at %.2f s, wrists L %.2f %.2f R %.2f %.2f (down, out from the shoulder) at (%.1f, %.1f, %.1f); view at (%.1f, %.1f, %.1f) hidden %d car %d seat %d", a.id, a.animator->debug().mode,
                                   a.animator->debug().clip >= 0 ? rtx.clip(a.animator->debug().clip).name.c_str() : "none", double(a.animator->debug().clip_time),
                                   double(P(j[0]).y - P(j[2]).y), double(glm::length(glm::vec2(P(j[2]).x - P(j[0]).x, P(j[2]).z - P(j[0]).z))), double(P(j[1]).y - P(j[3]).y), double(glm::length(glm::vec2(P(j[3]).x - P(j[1]).x, P(j[3]).z - P(j[1]).z))), r.rf.model[3].x, r.rf.model[3].y, r.rf.model[3].z, vv ? vv->pos.x : 0.0f, vv ? vv->pos.y : 0.0f, vv ? vv->pos.z : 0.0f, vv ? int(vv->hidden) : -1, vv ? int(vv->car) : -1, vv ? int(vv->seat) : -1);
                    }
                }
            }
            // VIBE_LOG_BAR_HANDS=<n>: every n frames, the beach bar's bartender (style 12): where the feet, the hips and the
            // wrists are in the world, the hips' and wrists' reach in front of the feet, what plays (her hands against the counter)
            if (static const int lbh = std::getenv("VIBE_LOG_BAR_HANDS") ? std::max(1, std::atoi(std::getenv("VIBE_LOG_BAR_HANDS"))) : 0;
                lbh > 0 && frame_number_ % uint64_t(lbh) == 0 && r.view >= 0 && size_t(r.view) < npc_views_.size() && npc_views_[size_t(r.view)].style == 12) {
                const auto& rig = a.animator->set().runtime->rig();
                const auto M = a.animator->model();
                const int j[5] = { rig[anim::Role::Hips], rig[anim::Role::LeftHand], rig[anim::Role::RightHand], rig[anim::Role::LeftFoot], rig[anim::Role::RightFoot] };
                bool ok = true; for (int q : j) ok = ok && q >= 0 && size_t(q) < M.size();
                if (ok) {
                    auto W = [&](int q) { return glm::vec3(r.rf.model * M[size_t(q)][3]); };
                    const glm::vec3 o(r.rf.model[3]), f = glm::normalize(-glm::vec3(r.rf.model[2]));
                    auto fw = [&](const glm::vec3& p) { return double(glm::dot(p - o, f)); };
                    const auto& rtx = *a.animator->set().runtime;
                    log::infof("[bar-hands] body %u at (%.2f %.2f %.2f) fwd (%.2f %.2f): %s at %.2f s; hips %.2f up %.2f fwd; wrist L %.2f up %.2f fwd, R %.2f up %.2f fwd; feet %.2f / %.2f fwd",
                               a.id, double(o.x), double(o.y), double(o.z), double(f.x), double(f.z),
                               r.in.action_clip >= 0 ? rtx.clip(r.in.action_clip).name.c_str() : "the plain stand", double(r.in.action_time),
                               double(W(j[0]).y - o.y), fw(W(j[0])), double(W(j[1]).y - o.y), fw(W(j[1])), double(W(j[2]).y - o.y), fw(W(j[2])), fw(W(j[3])), fw(W(j[4])));
                    // (2026-12-10, agent "left": the line above is the ANIMATOR's pose - the clip on the canonical skeleton, before
                    //  her own body's fit and the limb guard. What is DRAWN - her own joints after build_fit, the limb guard and the
                    //  joint limits, as body_push_pose left them - and the counter's top as the guard has it)
                    static const int kH[2] = { body_bone("LeftHand"), body_bone("RightHand") };
                    if (kH[0] >= 0 && kH[1] >= 0 && size_t(std::max(kH[0], kH[1])) < body_Pb_.size() && a.palette >= 0) {
                        const PersonLook L = people_look(a.person, a.dress);
                        const glm::mat4 D = r.rf.model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
                        auto Wd = [&](int s) { return glm::vec3(D * glm::vec4(body_Pb_[size_t(kH[s])], 1.0f)); };
                        const npc::View* vv = r.view >= 0 && size_t(r.view) < npc_views_.size() ? &npc_views_[size_t(r.view)] : nullptr;
                        float top = -1.0f;
                        for (int i = 0; i < r.lw.n; ++i) if (r.lw.touch[i] & anim::limb::kTop) top = vv ? vv->aim.y - o.y : -1.0f;
                        log::infof("[bar-hands]   drawn wrists L %.3f up %.2f fwd, R %.3f up %.2f fwd; the counter's top %.3f up (%s; guard weight %.2f)",
                                   double(Wd(0).y - o.y), fw(Wd(0)), double(Wd(1).y - o.y), fw(Wd(1)), double(top), top > 0.0f ? "a guard shape" : "no guard shape", double(r.lw.weight));
                    }
                }
            }
            // (VIBE_LOG_NPC: at the bar, where the clip had the wrists against the counter - in front of its edge, over its top - and how much the rest layer moved them)
            if (static const bool lg = std::getenv("VIBE_LOG_NPC") != nullptr; lg && frame_number_ % 300 == 0 && r.in.rest_hands) {
                const glm::vec3 wl = a.animator->rest_wrist_before(0), wr = a.animator->rest_wrist_before(1);
                log::infof("[npc]   at the bar: body %u, the clip's wrists L %.2f m past the edge %.2f m over the top, R %.2f / %.2f; put on the counter %.2f / %.2f",
                           a.id, double(-wl.z - r.in.rest_edge), double(wl.y - r.in.rest_top), double(-wr.z - r.in.rest_edge), double(wr.y - r.in.rest_top),
                           double(a.animator->rest_weight(0)), double(a.animator->rest_weight(1)));
            }
        }
        a.prev_model = a.fresh_pose ? r.rf.model : a.model;
        a.fresh_pose = false;
        a.model = r.rf.model;
        if (a.die) {
            // Shot (npc_bolt_hits): this pose goes to the physics as a body that falls, pushed by
            // the shot; the NPC engine has that person leave its world (the authority's; a copy
            // of it keeps the person out of sight until it has followed: npc_gone_).
            a.die = false;
            if (a.lod >= 3) { r.in.lod = 2; r.in.dt = 0.0f; pose_character(*a.animator, r.in, nullptr); }
            const glm::mat4 vi(glm::vec4(std::cos(a.dying_st.yaw), 0.0f, std::sin(a.dying_st.yaw), 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f),
                               glm::vec4(-std::sin(a.dying_st.yaw), 0.0f, std::cos(a.dying_st.yaw), 0.0f), glm::vec4(r.rf.eye, 1.0f));
            if (npc_ && a.id >= 1 && a.id <= uint32_t(npc::kMaxViews)) { if (npc_->replica()) npc_gone_[a.id - 1] = 3.0f;
                // (2026-12-04: a world that will not let him go must not have him drawn again in the same seat at once -
                //  a body more with every shot, "a car parked with dozens of people inside"; said, so the cause is found)
                else if (!npc_->kill(int(a.id) - 1)) { npc_gone_[a.id - 1] = 20.0f; log::warnf("[npc] person %d fell but the NPC world keeps him: out of sight for 20 s", int(a.id) - 1); } }
            // (the driver of a car that has nobody of the NPC world at its wheel: the car's to lose)
            if (npc_ && a.id >= 1000u && a.id < 1000u + uint32_t(npc::kMaxViews)) { if (npc_->replica()) npc_nodriver_[a.id - 1000u] = 3.0f; else if (!npc_->kill(int(a.id - 1000u))) npc_nodriver_[a.id - 1000u] = 20.0f; }
            // On its feet: the reaction first (npc_dying_pose). On a seat, or in the middle of
            // sitting down or getting into a car (the hips carried by a warp): the physics' at once.
            const glm::vec3 fwd(std::sin(a.dying_st.yaw), 0.0f, -std::cos(a.dying_st.yaw));
            const glm::vec3 right(-fwd.z, 0.0f, fwd.x);
            const glm::vec3 origin(r.rf.model[3]);
            const float lateral = glm::dot(a.hit_pos - origin, right);        // + the body's right side
            const ShotPick pick = pick_shot_clip(a.hit_pos.y - origin.y, lateral, glm::dot(a.hit_dir, fwd) < 0.0f, glm::length(r.in.velocity), a.id);
            const ShotClip& sc = *pick.clip;
            static const bool no_death_clips = std::getenv("VIBE_NO_DEATH_CLIPS") != nullptr;
            // (struck by a car or thrown by a blast - car_hits.cpp: no reaction of its own, the physics' at once)
            const int clip = (r.in.seated || r.in.action_warp || no_death_clips || a.hit_kind != 0 || !sc.play) ? -1 : anim_set_.runtime->find_clip(sc.name);
            if (clip < 0) {
                // (shot in a car that drives: the body goes on at the car's speed - npc_hit put it in dying_st)
                // (not in one: what he moves at on his own - a warp's velocity is not the body's: npc/hit_physics.h shot_start_velocity)
                const glm::vec3 vel = r.in.seated ? glm::vec3(a.dying_st.vx, 0.0f, a.dying_st.vz) : a.hit_kind != 0 ? r.in.velocity : hit::shot_start_velocity(r.in.velocity, false);
                CorpseBlow bl; bl.kind = a.hit_kind; bl.vel = a.hit_vel; bl.edge = a.hit_edge; bl.walk = glm::length(glm::vec2(vel.x, vel.z));
                bl.fate = a.hit_kind == 1 ? (a.hit_lives ? 1 : 0) : a.hit_kind == 2 ? 0 : -1;
                corpse_spawn(r.rf.model, vi, vel, a.hit_pos, a.hit_dir, std::max(a.hit_power, 0.6f), nullptr, &a, &bl);
                a.hit_kind = 0; a.hit_lives = false;
                a.id = 0; a.present = false; a.drawn = false; a.palette = -1;
                continue;
            }
            NpcDying d;
            d.in = r.in; d.model = r.rf.model; d.view_inv = vi; d.clip = clip; d.hand = sc.hand;
            {   // the bullet's own push where it struck, on top of the reaction (CharacterAnimator::impact_layer)
                const glm::mat4 inv = glm::inverse(r.rf.model);
                d.in.impact_seq = r.in.impact_seq + 1u;
                d.in.impact_point = glm::vec3(inv * glm::vec4(a.hit_pos, 1.0f));
                d.in.impact_dir = glm::mat3(inv) * a.hit_dir;
                d.in.impact_power = std::max(a.hit_power, 1.0f);
                d.in.impact_limp = true;
            }
            d.hit_pos = a.hit_pos; d.hit_dir = a.hit_dir;
            d.model0 = r.rf.model; d.knock = pick.knock;
            {
                // WHICH WAY IT GOES DOWN (pick_shot_clip's fit). The take's own travel to the
                // hand-over (or, if it hardly moves, what its prompt asked for), in the world;
                // played left for right when the shot's side is the other one; then the body is
                // turned, over the first third of a second, by up to 35 degrees so that it goes
                // down the way the shot pushed it.
                const anim::Transform rm = a.animator ? a.animator->action_root(clip, sc.hand) : anim::Transform{};
                glm::vec3 trav(rm.t.x, 0.0f, rm.t.z);
                float yaw = glm::cross(glm::vec3(0.0f, 0.0f, -1.0f), rm.r * glm::vec3(0.0f, 0.0f, -1.0f)).y;
                if (glm::length(trav) < 0.25f) { glm::vec3 t0; float y0; shot_clip_authored(sc.name, t0, y0); trav = t0; if (std::abs(yaw) < 0.2f) yaw = y0; }
                const glm::mat3 M(r.rf.model);
                auto world_of = [&](glm::vec3 m, bool mir) { if (mir) m.x = -m.x; glm::vec3 w = M * m; w.y = 0.0f; return w; };
                glm::vec3 s(a.hit_dir.x, 0.0f, a.hit_dir.z);
                s = glm::length(s) > 1e-3f ? glm::normalize(s) : -fwd;
                glm::vec3 want = s;
                switch (pick.fit) {
                case kFitLegSide: d.mirror = (glm::dot(world_of(trav, false), right) > 0.0f) != (lateral > 0.0f); break;
                case kFitSideHit: d.mirror = (glm::dot(world_of(trav, false), right) > 0.0f) != (lateral > 0.0f); break;
                case kFitSpin: {
                    // (the struck shoulder is driven back: a turn about the up axis of r x s; + = to the left)
                    const float torque = glm::cross(right * lateral, s).y;
                    d.mirror = (yaw > 0.0f) != (torque > 0.0f);
                    break;
                }
                case kFitTowardShooter: want = -s; [[fallthrough]];
                case kFitPush: {
                    const float keep = glm::dot(world_of(trav, false), want), flip = glm::dot(world_of(trav, true), want);
                    d.mirror = std::abs(trav.x) > 0.15f && flip > keep + 0.05f;
                    break;
                }
                default: break;
                }
                if ((pick.fit == kFitPush || pick.fit == kFitTowardShooter) && glm::length(trav) > 0.05f) {
                    const glm::vec3 tw = glm::normalize(world_of(trav, d.mirror));
                    const float ang = std::atan2(glm::cross(tw, want).y, glm::dot(tw, want));     // + = about +y
                    d.turn = glm::clamp(ang, -0.61f, 0.61f);
                }
                log::infof("[npc] person %u goes down: %s%s, struck %.2f m up, %.2f m %s of the middle; turned %.0f deg", a.id - 1, sc.name,
                           d.mirror ? " (left for right)" : "", double(a.hit_pos.y - origin.y), double(std::abs(lateral)), lateral > 0.0f ? "right" : "left", double(glm::degrees(d.turn)));
            }
            a.view_inv = r.rf.view_inv; a.eye = r.rf.eye; a.drawn = a.lod < 3 && a.palette >= 0;
            d.av = std::move(a);
            a = MpAvatar{};
            d.av.id = 5000u + d.av.id;
            if (npc_dying_.size() < 8) npc_dying_.push_back(std::move(d));
            continue;
        }
        a.view_inv = r.rf.view_inv;
        a.eye = r.rf.eye;
        a.mesh_lod = body_mesh_lod(r.rf.eye, a.mesh_lod);
        a.drawn = a.lod < 3 && a.palette >= 0;
    }
}

// AN NPC'S MUZZLE (2026-12-10, agent "cops"; vk_engine.h npc_muzzle): the gun draw_npc_bodies draws for that body - the MR-7
// at its view frame times the animator's weapon offset (recoil included) - and its muzzle (props.cpp rifle_muzzle_), as
// engine/held_muzzle.h. A body of the NPC world is the view index + 1 (`a.id`, as wanted_world.cpp finds it).
bool VulkanEngine::npc_muzzle(uint32_t agent_index, glm::vec3& pos, glm::vec3& dir) const {
    for (const MpAvatar& a : npc_bodies_) {
        if (a.id != agent_index + 1u) continue;
        if (!a.present || !a.drawn || a.unarmed || a.corpse || !a.animator) return false;
        held::muzzle_world(a.view_inv, a.weapon_offset, a.pistol ? pistol_muzzle_ : held_muzzle(true), pos, dir);
        return true;
    }
    return false;
}

void VulkanEngine::draw_npc_bodies(
VkCommandBuffer cmd, const glm::mat4& vp) {
    // (an armed body holds the rifle and shows its own shots - wanted_world.cpp - not the local player's weapon and flash)
    const float sv_recoil = recoil_timer_, sv_muzzle = muzzle_flash_timer_; const int sv_weapon = weapon_; const bool sv_flash = flashlight_on_;
    for (MpAvatar& a : npc_bodies_) {
        if (!a.id || !a.drawn) continue;
        recoil_timer_ = a.recoil_t; muzzle_flash_timer_ = a.muzzle_t; weapon_ = 2; flashlight_on_ = false;
        mp_->draw = &a;
        draw_viewmodel(cmd, vp, a.view_inv);       // (the body alone: `unarmed`)
        mp_->draw = nullptr;
    }
    recoil_timer_ = sv_recoil; muzzle_flash_timer_ = sv_muzzle; weapon_ = sv_weapon; flashlight_on_ = sv_flash;
    for (NpcDying& d : npc_dying_) {
        if (!d.av.drawn) continue;
        d.av.unarmed = true;
        mp_->draw = &d.av;
        draw_viewmodel(cmd, vp, d.av.view_inv);
        mp_->draw = nullptr;
    }
    // WHAT THEY CARRY (carry::): in the hands of the shown bodies, and what lies where somebody set
    // it down - a cup on a table, a toolbox beside a tank. The world pipeline, plain colours.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
    auto draw_thing = [&](uint8_t item, const glm::mat4& W) {
        const carry::Thing t = carry::thing(item);
        for (int i = 0; i < t.n; ++i) {
            const carry::Piece& p = t.p[i];
            const Mesh& m = p.mesh == 0 ? cube_mesh_ : cylinder_mesh_;
            if (!m.index_count) continue;
            const glm::mat4 M = W * glm::translate(glm::mat4(1.0f), p.at) * glm::scale(glm::mat4(1.0f), p.size);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &m.vertex_buffer, &off);
            vkCmdBindIndexBuffer(cmd, m.index_buffer, 0, VK_INDEX_TYPE_UINT32);
            PushConstants pc{};
            pc.mvp = vp * M;
            pc.model = M;
            pc.prev_mvp = prev_view_proj_valid_ ? prev_view_proj_ * M : pc.mvp;
            pc.color = glm::vec4(p.color * (1.0f + 2.5f * p.glow), 1.0f);
            pc.emissive = glm::vec4(0.0f);
            pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, -1.0f);
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
            vkCmdDrawIndexed(cmd, m.index_count, 1, 0, 0, 0);
        }
    };
    for (size_t b = 0; b < npc_bodies_.size() && b < size_t(kNpcBodies); ++b) {
        const MpAvatar& a = npc_bodies_[b];
        const carry::Shown& sh = g_carry_shown[b];
        if (!a.id || !a.drawn || !sh.item || sh.id != a.id) continue;
        glm::mat4 build(1.0f);
        if (a.person && people_ && people_->ok) {
            const PersonLook L = people_look(a.person, a.dress);
            build = glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
        }
        draw_thing(sh.item, a.model * build * sh.M);
    }
    // ... and the tools (carry::kBroom ...): where the posed hands have them
    auto draw_pieces = [&](const carry::Piece* ps, int n, const glm::mat4& W) {
        for (int i = 0; i < n; ++i) {
            const carry::Piece& p = ps[i];
            const Mesh& m = p.mesh == 0 ? cube_mesh_ : cylinder_mesh_;
            if (!m.index_count) continue;
            const glm::mat4 M = W * glm::translate(glm::mat4(1.0f), p.at) * glm::scale(glm::mat4(1.0f), p.size);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &m.vertex_buffer, &off);
            vkCmdBindIndexBuffer(cmd, m.index_buffer, 0, VK_INDEX_TYPE_UINT32);
            PushConstants pc{};
            pc.mvp = vp * M;
            pc.model = M;
            pc.prev_mvp = prev_view_proj_valid_ ? prev_view_proj_ * M : pc.mvp;
            pc.color = glm::vec4(p.color * (1.0f + 2.5f * p.glow), 1.0f);
            pc.emissive = glm::vec4(0.0f);
            pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, -1.0f);
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
            vkCmdDrawIndexed(cmd, m.index_count, 1, 0, 0, 0);
        }
    };
    for (size_t b = 0; b < npc_bodies_.size() && b < size_t(kNpcBodies); ++b) {
        const MpAvatar& a = npc_bodies_[b];
        const carry::Shown& sh = g_carry_shown[b];
        if (!a.id || !a.drawn || !sh.tool || !sh.tool_ok || sh.id != a.id) continue;
        glm::mat4 build(1.0f);
        if (a.person && people_ && people_->ok) {
            const PersonLook L = people_look(a.person, a.dress);
            build = glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
        }
        if (sh.tool == 1) draw_pieces(carry::kBroom, 3, a.model * build * sh.T[0]);
        else if (sh.tool == 2) draw_pieces(carry::kRake, 3, a.model * build * sh.T[0]);
        else for (int s2 = 0; s2 < 2; ++s2) draw_pieces(carry::kWand, 2, a.model * build * sh.T[s2]);
    }
    // THE DRINK SERVED in a talk (people/talk.cpp): a glass on the counter - the drink, a pale rim and foot, its garnish
    {
        glm::mat4 W; int kind = 0;
        if (talk_glass(W, kind)) {
            static const glm::vec3 kDrink[4] = { { 0.55f, 0.36f, 0.12f }, { 0.58f, 0.74f, 0.34f }, { 0.70f, 0.08f, 0.16f }, { 0.93f, 0.82f, 0.40f } };
            const glm::vec3 drink = kDrink[std::clamp(kind, 0, 3)];
            const carry::Piece glass[] = {
                { 1, { 0.0f, 0.006f, 0.0f }, { 0.036f, 0.006f, 0.036f }, { 0.78f, 0.84f, 0.86f }, 0.0f },      // the foot
                { 1, { 0.0f, 0.056f, 0.0f }, { 0.033f, 0.044f, 0.033f }, drink, 0.04f },                       // the drink
                { 1, { 0.0f, 0.104f, 0.0f }, { 0.037f, 0.006f, 0.037f }, kind == 1 ? glm::vec3(0.94f) : glm::vec3(0.80f, 0.86f, 0.88f), 0.0f },      // the rim (salt on the Salt & Lime)
                { 1, { 0.028f, 0.112f, 0.0f }, { 0.016f, 0.004f, 0.016f }, kind == 2 ? glm::vec3(0.80f, 0.06f, 0.10f) : glm::vec3(0.36f, 0.62f, 0.12f), 0.0f },      // a lime wheel / a cherry
                { 1, { -0.012f, 0.13f, 0.004f }, { 0.0035f, 0.05f, 0.0035f }, { 0.95f, 0.95f, 0.92f }, 0.0f },     // a straw
            };
            draw_pieces(glass, 5, W);
        }
    }
    const glm::vec3 eye = current_frame_view_.eye_pos;
    for (const npc::View& v : npc_views_) {
        const uint8_t placed = uint8_t(v.item >> 4);
        if (!placed || v.kind != npc::Kind::Person || v.hidden || v.act == npc::Act::PickUp) continue;
        if (glm::distance(v.pos, eye) > 70.0f) continue;
        const int kind = v.pose == npc::Pose::Sit ? (v.style == 4 ? 2 : (v.style >= 1 && v.style <= 3) ? 1 : 3) : 0;
        const glm::vec3 at = npc::item_place(v.pos, v.yaw, kind, v.aim);
        draw_thing(placed, glm::translate(glm::mat4(1.0f), at) * glm::rotate(glm::mat4(1.0f), -v.yaw, glm::vec3(0.0f, 1.0f, 0.0f)) *
                           carry::set_down(placed, glm::vec3(0.0f)));
    }
}

}  // namespace vibe

namespace vibe {

// THE CROWD (npc/crowd.h; npc.cpp "THE CROWD") as heard, logged and tested here.
//   SCREAMS   where somebody starts to run (every machine: from the moods in the views - a replica too),
//             three in five of them, at most two a second and three at once, within 160 m: a woman one of
//             two screams, a man a shout (engine/scream_synth.h, written to assets/sounds/scream_<n>.wav
//             the first time).
//   VIBE_LOG_CROWD=1          the crowd's events (threats heard, moods changed, the curious sent) and, every
//                             60 frames, how many are calm, alert, fleeing, hiding, gathering.
//   VIBE_CROWD_CAM=station|stop[,<metres>[,<height>]]   the eye is put that far from the station's forecourt
//                             (the middle of its people) or the bus stop with the most people waiting, looking
//                             at it, and held there (with VIBE_TEST_HOLD). VIBE_TEST_FIRE=<frame> then fires
//                             the player's gun from there.
//   VIBE_TEST_CROWD_KILL=<frame>   the person nearest the eye (with a body drawn) is shot dead from the eye.
void VulkanEngine::npc_crowd_show(float dt) {
    if (!npc_) return;
    static std::vector<uint8_t> was;
    static int scream_state = 0;                   // 0 not tried, 1 ready, -1 none
    static float budget = 3.0f;
    budget = std::min(3.0f, budget + dt * 2.0f);
    const bool fresh = was.size() != npc_views_.size();
    if (fresh) was.assign(npc_views_.size(), 0);
    const glm::vec3 ear = player_.eye_position();
    for (size_t i = 0; i < npc_views_.size(); ++i) {
        const npc::View& v = npc_views_[i];
        const uint8_t m = (v.kind == npc::Kind::Person && !v.hidden) ? v.mood : uint8_t(0);
        const npc::Mood now = npc::mood_of(m), before = npc::mood_of(was[i]);
        was[i] = m;
        if (fresh || now != npc::Mood::Flee || before == npc::Mood::Flee || before == npc::Mood::Hide) continue;
        const uint32_t h = (uint32_t(v.id) * 2654435761u) >> 16;
        if (h % 5u >= 3u || budget < 1.0f || !audio_ || !world_sound_ || glm::distance(v.pos, ear) > 160.0f) continue;
        if (scream_state == 0) {
            scream_state = 1;
            for (int k = 0; k < 3; ++k) {
                char path[64]; std::snprintf(path, sizeof(path), "assets/sounds/scream_%d.wav", k + 1);
                std::error_code ec;
                bool there = std::filesystem::exists(path, ec);
                if (!there) {
                    there = glass_synth::write_wav(path, scream_synth::make(k));
                    log::infof("[crowd] sound %s: %s (engine/scream_synth.h)", path, there ? "made now" : "could not be written");
                }
                if (there) audio_->load_clip(ClipID(int(ClipID::Scream1) + k), path); else scream_state = -1;
            }
        }
        if (scream_state < 0) continue;
        const bool female = people_look(((uint32_t(v.id)) << 8 | uint32_t(v.look)) + 1u, uint8_t(npc::dress_of(v.look))).female;
        const int variant = female ? int((h >> 3) % 2u) : 2;
        world_sound_->play_at(ClipID(int(ClipID::Scream1) + variant), v.pos + glm::vec3(0.0f, 1.6f, 0.0f), female ? 0.9f : 0.8f, 0.12f, 0.15f);
        budget -= 1.0f;
    }
    // VIBE_LOG_CROWD
    static const bool lg = std::getenv("VIBE_LOG_CROWD") != nullptr;
    if (!npc_->replica()) {
        const std::string cl = npc_->crowd_log();      // (taken every frame, logged or not)
        if (lg) { std::istringstream ls(cl); for (std::string line; std::getline(ls, line);) log::infof("[crowd] %s", line.c_str()); }
    }
    if (lg && frame_number_ % 60 == 0) {
        const npc::World::CrowdCount c = npc_->crowd_count();
        log::infof("[crowd] calm %d, alert %d, fleeing %d, hiding %d, gathering %d | bodies %d, threats %d, drivers spooked %d, commuters running %d (frame %llu)",
                   c.calm, c.alert, c.fleeing, c.hiding, c.gathering, c.bodies, c.threats, c.cars_spooked, c.commuters_running, static_cast<unsigned long long>(frame_number_));
    }
    // VIBE_CROWD_CAM
    if (static const char* cc = std::getenv("VIBE_CROWD_CAM"); cc) {
        static bool placed = false;
        static glm::vec3 eye{0.0f}, look{0.0f};
        if (!placed) {
            char where[16] = { 0 }; float dist = 16.0f, up = 5.0f;
            std::sscanf(cc, "%15[^,],%f,%f", where, &dist, &up);
            glm::vec3 c(0.0f); bool ok = false;
            if (std::string(where) == "stop") {
                int best = 0;
                for (int i = 0; i < 64; ++i) {
                    glm::vec3 kerb; float yaw;
                    if (!npc_->bus_stop(i, kerb, yaw)) break;
                    int n = 0;
                    for (const npc::View& v : npc_views_) n += (v.kind == npc::Kind::Person && !v.hidden && glm::distance(v.pos, kerb) < 8.0f) ? 1 : 0;
                    if (n > best) { best = n; c = kerb; ok = true; }
                }
            } else {
                glm::vec3 s(0.0f); int n = 0;
                for (const npc::View& v : npc_views_) if (v.kind == npc::Kind::Person && !v.hidden && glm::distance(v.pos, station_pos_) < 60.0f) { s += v.pos; ++n; }
                if (n >= 3) { c = s / float(n); ok = true; }
            }
            if (ok) {
                glm::vec2 d(player_.position.x - c.x, player_.position.z - c.z);
                d = glm::dot(d, d) > 1.0f ? glm::normalize(d) : glm::vec2(0.0f, 1.0f);
                eye = c + glm::vec3(d.x * dist, up, d.y * dist); look = c + glm::vec3(0.0f, 1.0f, 0.0f);
                placed = true;
                log::infof("[crowd] the eye is put %.0f m from the %s at (%.1f, %.1f, %.1f), looking at (%.1f, %.1f, %.1f)", double(dist), where, eye.x, eye.y, eye.z, c.x, c.y, c.z);
            }
        }
        // (once a body lies there - VIBE_TEST_CROWD_KILL - the eye turns to it, from the same side: to watch the ring form)
        static bool on_body = false;
        if (placed && !on_body)
            for (const Corpse& c : corpses_) {
                if (!c.rag || c.age < 1.5f) continue;
                glm::vec3 p = c.p0[0]; glm::quat q = c.q0[0];
                if (physics_) physics_->ragdoll_part(c.rag, 0, p, q);
                glm::vec2 d(eye.x - p.x, eye.z - p.z);
                d = glm::dot(d, d) > 1.0f ? glm::normalize(d) : glm::vec2(0.0f, -1.0f);
                eye = p + glm::vec3(d.x * 11.0f, 6.0f, d.y * 11.0f); look = p;
                on_body = true;
                log::infof("[crowd] the eye turns to the body at (%.1f, %.1f, %.1f)", p.x, p.y, p.z);
                break;
            }
        if (placed) {
            const glm::vec3 d = glm::normalize(look - eye);
            player_.position = eye - (player_.eye_position() - player_.position);
            player_.velocity = glm::vec3(0.0f);
            player_.yaw = std::atan2(d.x, -d.z);
            player_.pitch = std::asin(glm::clamp(d.y, -1.0f, 1.0f));
            prev_player_position_ = player_.position;
            globe_moved_player_ = true;
        }
    }
    // VIBE_TEST_CROWD_KILL
    if (static const int kk = std::getenv("VIBE_TEST_CROWD_KILL") ? std::atoi(std::getenv("VIBE_TEST_CROWD_KILL")) : -1; kk >= 0 && int(frame_number_) == kk) {
        int best = -1; float bd = 1e9f;
        for (const MpAvatar& a : npc_bodies_) {
            if (!a.present || a.id < 1 || a.id > uint32_t(npc::kMaxViews) || a.id > npc_views_.size()) continue;
            const npc::View& v = npc_views_[a.id - 1];
            if (v.hidden || v.kind != npc::Kind::Person || v.pose == npc::Pose::Sit) continue;
            const float d = glm::distance(a.eye, current_frame_view_.eye_pos);
            if (d < bd) { bd = d; best = int(a.id) - 1; }
        }
        if (best >= 0) {
            const npc::View& v = npc_views_[size_t(best)];
            const glm::vec3 chest = v.pos + glm::vec3(0.0f, 1.25f, 0.0f);
            log::infof("[crowd] test: person %d shot dead at (%.1f, %.1f, %.1f), %.1f m from the eye", best, v.pos.x, v.pos.y, v.pos.z, double(bd));
            npc_hit(best, chest, glm::normalize(chest - current_frame_view_.eye_pos));
        } else log::infof("[crowd] test: nobody to shoot near the eye");
    }
}
}  // namespace vibe
