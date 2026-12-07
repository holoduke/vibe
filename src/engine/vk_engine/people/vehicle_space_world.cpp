// ONE SPACE FOR EVERY VEHICLE IN THE GAME (2026-12-01, the owner: "Ambulances can drive through cars. Let
// other cars move out of the way. And no ghosting. Never."). The space itself - outlines, the guard, the look
// ahead, sirens - is npc/vehicle_space.h. Here, on the machine that steps the NPC systems (the host, or one
// playing alone), every frame:
//   * the players' cars (every car of jeep_all_ that stands somewhere: driven, parked, another player's) and
//     the players on foot are put in it - the NPC vehicles keep behind them and are never moved into them;
//   * where the players are and look (what may be taken away or put on unseen);
//   * the systems are given it: the world's traffic and the commuters (npc::World), the ambulances
//     (npc::Medic), the quarry's lorries (npc::Quarry). Each registers its own vehicles and asks the space.
// A client's systems are replicas (they only show the host's): nothing is given to them.
// Hooks: VIBE_NO_VSPACE=1 (no shared space: every system for itself, as before - for comparison);
// VIBE_LOG_OVERLAP=1 (after every frame's steps, every pair of vehicles whose outlines overlap deeper than
// 5 cm: each new pair is logged as it begins, and every 600 frames a census - vehicles in the space,
// overlapping pairs now, frames with any, the most at once - split into NPC with NPC and NPC with a player's car).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/medic.h"
#include "engine/vk_engine/state/quarry.h"
#include "engine/vk_engine/state/works.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "npc/medic.h"
#include "npc/quarry.h"
#include "npc/works.h"
#include "npc/vehicle_space.h"
#include "npc/car_kinds.h"
#include "npc/npc.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <unordered_map>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

namespace {
npc::VehicleSpace& the_space() { return srv().space(); }      // (the server module's: src/server/server.h)
struct OverlapLog {
    std::set<std::pair<uint32_t, uint32_t>> now;
    long frames = 0, frames_with = 0, pairs_begun = 0, npc_pairs_begun = 0;
    int most = 0;
};
OverlapLog& olog() { static OverlapLog o; return o; }
bool vspace_off() { static const bool off = std::getenv("VIBE_NO_VSPACE") != nullptr; return off; }
}  // namespace

// (car_hits.cpp: the strikes the guard noted, somebody asked aside) the space, or none
npc::VehicleSpace* vspace_ptr() { return vspace_off() ? nullptr : &the_space(); }

// (npc_tick, the stepping machine's, before the systems step) the players in the space, the systems given it
void VulkanEngine::vspace_tick(const std::vector<glm::vec3>& feet, const std::vector<glm::vec3>& eyes, const std::vector<glm::vec2>& eye_dirs) {
    npc::VehicleSpace* S = vspace_off() ? nullptr : &the_space();
    if (npc_) npc_->set_space(S);
    if (medic_ && medic_->sim && !medic_->sim->replica()) { medic_->sim->set_space(S); medic_->sim->set_planner(npc_ ? &npc_->planner() : nullptr); }
    if (quarry_ && quarry_->sim && !quarry_->sim->replica()) quarry_->sim->set_space(S);
    // (2026-12-07, the owner: "some cars can ghost through other cars. tow trucks for example". THE ROAD WORKS were never
    //  given the space in the game - only the server module's own loop did (server.cpp), which the game does not run: the
    //  repair teams' vehicles and the recovery trucks were in nobody's space and their guard was off - they drove through
    //  everything and everything through them. Found with VIBE_LOG_OVERLAP_DRAWN: the drawn truck and a commuter in each
    //  other, and no recovery truck in the space at all.)
    if (works_ && works_->sim && !works_->sim->replica()) works_->sim->set_space(S);
    if (!S) return;
    S->set_eyes(eyes, eye_dirs);
    S->drop_system(npc::VSys::Player);
    for (size_t i = 0; i < jeep_all_.size(); ++i) {
        const JeepState& J = *jeep_all_[i];
        if (!J.loaded || !J.posed) continue;
        float hx, z0, z1; J.body_box(hx, z0, z1);
        const glm::vec3 c(J.st.body * glm::vec4(0.0f, 0.0f, 0.5f * (z0 + z1), 1.0f));
        if (!std::isfinite(c.x + c.z) || c.y < -1000.0f) continue;
        const glm::vec3 f = -glm::vec3(J.st.body[2]);
        npc::VBox b = npc::vs_box(npc::vs_key(npc::VSys::Player, uint32_t(i)), c, std::atan2(f.x, -f.z), 0.5f * (z1 - z0), hx, 0.0f, npc::kVsPhysical);
        if (std::isfinite(J.st.velocity.x + J.st.velocity.z)) b.vel = glm::vec2(J.st.velocity.x, J.st.velocity.z);
        S->put(b);
    }
    signals_space(*S);                     // (the red traffic lights' bars: signals.cpp)
    S->drop_system(npc::VSys::Walker);
    for (size_t i = 0; i < feet.size(); ++i)
        S->put(npc::vs_box(npc::vs_key(npc::VSys::Walker, uint32_t(i)), feet[i], 0.0f, 0.35f, 0.35f, 0.0f, npc::kVsPerson));
}

// A car put at `pos` facing `yaw` (as a View's): would it touch any vehicle or anybody on foot of the space? (The
// players' parked cars are put in their bays a few seconds into the game, when the NPC world is already alive: one
// stood on a man walking across the car park - npc/vehicle_space.h. Without a space: free.)
bool VulkanEngine::vspace_free(glm::vec3 pos, float yaw, float half_l, float half_w) const {
    if (vspace_off()) return true;
    return the_space().free(npc::vs_box(npc::vs_key(npc::VSys::None, 0xFFFFFFu), pos, yaw, half_l, half_w), 0.3f);
}

// (npc_tick, after every system has stepped) VIBE_LOG_OVERLAP, VIBE_LOG_SIREN, VIBE_SIREN_CAM
namespace {
// THE JAM METER (2026-12-05, the owner: "a huge traffic jam, all waiting for a hole in the road"): every vehicle of
// the NPC systems in the one space that stands (under 0.5 m/s, not parked) - how long it has stood, in the NPC
// world's seconds; every ten of those seconds a line per hole in the road (the space's Hazard boxes): how many
// stand within 400 m of it, the longest of them, the longest any vehicle ever stood there; and the longest stand
// of ALL vehicles within 3 km of the eye. The proof that nobody waits for ever.
void jam_meter(npc::VehicleSpace& S, glm::vec3 eye) {
    // VIBE_LOG_JAM=1: the jam meter's line every 10 s of NPC time ([jam] hole at ...: queue, longest wait now, longest ever)
    static const bool on = std::getenv("VIBE_LOG_JAM") != nullptr;
    if (!on) return;
    static const float fast = std::getenv("VIBE_NPC_FAST") ? float(std::atof(std::getenv("VIBE_NPC_FAST"))) : 1.0f;
    struct St { glm::vec2 at{0.0f}; float stood = 0.0f; uint32_t seen = 0; };
    static std::unordered_map<uint32_t, St> st;
    static std::unordered_map<int64_t, float> worst;      // (per hole, by its place in 4 m cells: the longest stand ever)
    static float worst_all = 0.0f, clock = 0.0f, next = 10.0f;
    static uint32_t tick = 0;
    static auto t0 = std::chrono::steady_clock::now();
    const auto t1 = std::chrono::steady_clock::now();
    const float dt = std::min(0.1f, std::chrono::duration<float>(t1 - t0).count()) * fast;
    t0 = t1; clock += dt; ++tick;
    if (tick == 1 && highway::ready()) {      // (where the course runs: every 500 m of it, to put a test bomb on)
        const auto& P = highway::line_points(0);
        std::string s; float along = 0.0f, said = -1e9f;
        for (size_t i = 0; i < P.size(); ++i) {
            if (i) along += glm::distance(P[i - 1], P[i]);
            if (along - said < 500.0f) continue;
            said = along; char b[48]; std::snprintf(b, sizeof(b), " %.0f:(%.0f, %.0f)", double(along), double(P[i].x), double(P[i].z)); s += b;
        }
        log::infof("[jam] the course, every 500 m:%s", s.c_str());
    }
    std::vector<const npc::VBox*> all, holes;
    S.around(glm::vec2(eye.x, eye.z), 3000.0f, all);
    auto vehicle = [](const npc::VBox* b) {
        const npc::VSys s = npc::vs_sys(b->key);
        return !(b->flags & (npc::kVsPerson | npc::kVsParked)) && (s == npc::VSys::Traffic || s == npc::VSys::Commute || s == npc::VSys::Quarry || s == npc::VSys::Medic || (s == npc::VSys::Works && npc::vs_index(b->key) < 1000));
    };
    float longest = 0.0f; uint32_t who = 0; glm::vec2 where{0.0f};
    for (const npc::VBox* b : all) {
        if (npc::vs_sys(b->key) == npc::VSys::Hazard) { if (npc::vs_index(b->key) < 0x800000u) holes.push_back(b); continue; }
        if (!vehicle(b)) continue;
        St& s = st[b->key];
        if (s.seen + 1 != tick || glm::distance(s.at, b->c) > 1.0f) { s.at = b->c; s.stood = 0.0f; }
        else if (glm::length(b->vel) < 0.5f) s.stood += dt;
        s.seen = tick;
        if (s.stood > longest) { longest = s.stood; who = b->key; where = b->c; }
    }
    worst_all = std::max(worst_all, longest);
    if (clock < next) return;
    next = clock + 10.0f;
    for (auto it = st.begin(); it != st.end();) { if (it->second.seen != tick) it = st.erase(it); else ++it; }
    for (const npc::VBox* h : holes) {
        int queue = 0, by[11] = { 0 }; float most = 0.0f, most_by[11] = { 0.0f }; uint32_t mk = 0, mk_by[11] = { 0 }; glm::vec2 mp{0.0f};
        for (const npc::VBox* b : all) {
            if (!vehicle(b) || glm::distance(b->c, h->c) > 400.0f) continue;
            const St& s = st[b->key];
            if (s.stood > 1.0f) { ++queue; ++by[int(npc::vs_sys(b->key)) % 11]; { const int sy = int(npc::vs_sys(b->key)) % 11; if (s.stood > most_by[sy]) { most_by[sy] = s.stood; mk_by[sy] = b->key; } } if (s.stood > most) { most = s.stood; mk = b->key; mp = b->c; } }
        }
        float& w = worst[(int64_t(std::floor(h->c.x / 4.0f)) << 32) ^ int64_t(uint32_t(int32_t(std::floor(h->c.y / 4.0f))))];
        w = std::max(w, most);
        log::infof("[jam] t %.0f s: hole at (%.0f, %.0f): %d standing within 400 m (traffic %d, commuters %d, lorries %d), longest now %.0f s (%s at (%.0f, %.0f); longest commuter %.0f s (%s), traffic %.0f s), longest ever %.0f s", double(clock), double(h->c.x), double(h->c.y), queue, by[1], by[2], by[4], double(most), mk ? npc::VehicleSpace::name(mk).c_str() : "-", double(mp.x), double(mp.y), double(most_by[2]), mk_by[2] ? npc::VehicleSpace::name(mk_by[2]).c_str() : "-", double(most_by[1]), double(w));
    }
    // VIBE_JAM_AT=<x>,<z>[;<x>,<z>...]: the same line for places that are no hole - a junction, a gate (within 150 m)
    static const std::vector<glm::vec2> at = [] {
        std::vector<glm::vec2> v;
        if (const char* e = std::getenv("VIBE_JAM_AT"))
            for (const char* p = e; p && *p;) { glm::vec2 q; if (std::sscanf(p, "%f,%f", &q.x, &q.y) == 2) v.push_back(q); p = std::strchr(p, ';'); if (p) ++p; }
        return v;
    }();
    for (const glm::vec2& q : at) {
        int queue = 0, moving = 0; float most = 0.0f; uint32_t mk = 0; glm::vec2 mp{0.0f};
        for (const npc::VBox* b : all) {
            if (!vehicle(b) || glm::distance(b->c, q) > 150.0f) continue;
            const St& s = st[b->key];
            if (s.stood > 1.0f) { ++queue; if (s.stood > most) { most = s.stood; mk = b->key; mp = b->c; } } else ++moving;
        }
        log::infof("[jam] t %.0f s: at (%.0f, %.0f): %d standing within 150 m, %d moving; longest now %.0f s (%s at (%.0f, %.0f))", double(clock), double(q.x), double(q.y), queue, moving,
                   double(most), mk ? npc::VehicleSpace::name(mk).c_str() : "-", double(mp.x), double(mp.y));
    }
    log::infof("[jam] t %.0f s: %zu holes; longest stand now %.0f s (%s at (%.0f, %.0f)), longest ever %.0f s", double(clock), holes.size(), double(longest),
               who ? npc::VehicleSpace::name(who).c_str() : "-", double(where.x), double(where.y), double(worst_all));
}
}  // namespace

void VulkanEngine::vspace_check() {
    static const bool lg = std::getenv("VIBE_LOG_OVERLAP") != nullptr;
    static const bool ls = std::getenv("VIBE_LOG_SIREN") != nullptr;
    static const bool cam = std::getenv("VIBE_SIREN_CAM") != nullptr;
    if (vspace_off() || (npc_ && npc_->replica())) return;
    npc::VehicleSpace& S = the_space();
    // VIBE_SIREN_CAM=1: the eye goes with the first ambulance whose siren is on - 16 m behind it, 7 m up, looking
    // 30 m ahead of it (to see the cars ahead make way). VIBE_LOG_SIREN=1: once a second, every siren and what is
    // ahead of it on its way within 120 m: how far, how far right of its line, how fast.
    if (cam || ls) {
        std::vector<const npc::VBox*> all;
        for (uint32_t k = 0; k < uint32_t(npc::Medic::kFleet); ++k) {
            const npc::VBox* a = S.get(npc::vs_key(npc::VSys::Medic, k));
            if (!a || !(a->flags & npc::kVsSiren)) continue;
            const glm::vec2 f = a->fwd();
            if (cam && all.empty()) {
                const glm::vec2 e = a->c - f * 16.0f, t = a->c + f * 30.0f;
                player_.position = glm::vec3(e.x, a->y + 7.0f, e.y);
                player_.velocity = glm::vec3(0.0f);
                const glm::vec3 d = glm::vec3(t.x, a->y + 1.0f, t.y) - player_.eye_position();
                player_.yaw = std::atan2(d.x, -d.z);
                player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
                prev_player_position_ = player_.position;
                globe_moved_player_ = true;
            }
            all.push_back(a);
            // VIBE_TEST_YIELD=1: once the ambulance is on the course, three slow cars (9 m/s) of the traffic are put
            // 80, 110 and 140 m ahead of it in its lane (npc::World::add_car) - to see them make way. With
            // VIBE_SIREN_CAM the screenshot (--screenshot) is then taken the moment one of them, within 40 m ahead of
            // the siren, is 2 m or more right of its line (pulled over), whatever --screenshot-after says.
            static const bool ty = std::getenv("VIBE_TEST_YIELD") != nullptr;
            static bool added = false, shot = false;
            if (ty && !added && npc_ && highway::ready()) {
                const auto& P = highway::line_points(0);
                size_t bi = 0; float bd = 1e9f;
                for (size_t i = 0; i < P.size(); ++i) { const float d = glm::distance(glm::vec2(P[i].x, P[i].z), a->c); if (d < bd) { bd = d; bi = i; } }
                if (bd < 8.0f && P.size() > 2 && bi + 1 < P.size()) {
                    float s = 0.0f;
                    for (size_t i = 1; i <= bi; ++i) s += glm::distance(P[i - 1], P[i]);
                    const glm::vec2 t(P[bi + 1].x - P[bi].x, P[bi + 1].z - P[bi].z);
                    const int dir = glm::dot(t, f) >= 0.0f ? 1 : -1;
                    const float L = highway::course_length();
                    for (float d : { 80.0f, 110.0f, 140.0f }) {
                        const int id = npc_->add_car(std::fmod(s + float(dir) * d + 4.0f * L, L), dir, 9.0f);
                        if (id >= 0 && size_t(id) < npc_->state().size())
                            log::infof("[siren] test: a slow car (%d) put %.0f m ahead of %s at (%.0f, %.0f)", id, d, npc::VehicleSpace::name(a->key).c_str(), npc_->state()[size_t(id)].pos.x, npc_->state()[size_t(id)].pos.z);
                    }
                    added = true;
                }
            }
            if (cam && !shot && !opts_.screenshot_path.empty()) {
                std::vector<const npc::VBox*> nb;
                S.around(a->c, 40.0f, nb);
                for (const npc::VBox* o : nb) {
                    const glm::vec2 rel = o->c - a->c;
                    const float along = glm::dot(rel, f), right = -(rel.x * f.y - rel.y * f.x);
                    if (o == a || along < 6.0f || right < 2.0f || right > 5.0f || glm::dot(o->fwd(), f) < 0.8f || glm::length(a->vel) < 3.0f) continue;
                    opts_.screenshot_after_frames = int(frame_number_) + 2;
                    shot = true;
                    log::infof("[siren] cam: %s %.0f m ahead of %s, %.1f m right of its line at %.1f m/s - the screenshot", npc::VehicleSpace::name(o->key).c_str(), along, npc::VehicleSpace::name(a->key).c_str(), right, glm::length(o->vel));
                    break;
                }
            }
            if (ls && frame_number_ % 60 == 0) {
                std::string ahead;
                std::vector<const npc::VBox*> nb;
                S.around(a->c, 120.0f, nb);
                for (const npc::VBox* o : nb) {
                    if (o == a || (o->flags & npc::kVsPerson)) continue;
                    const glm::vec2 rel = o->c - a->c;
                    const float along = glm::dot(rel, f), side = rel.x * f.y - rel.y * f.x;      // (side: > 0 left of its line)
                    if (along <= 0.0f || std::abs(side) > 8.0f) continue;
                    char b[120];
                    std::snprintf(b, sizeof(b), " | %s %.0f m ahead, %.1f m %s, %.1f m/s", npc::VehicleSpace::name(o->key).c_str(), along, std::abs(side), side > 0.0f ? "left" : "right",
                                  glm::dot(o->vel, f));
                    ahead += b;
                }
                log::infof("[siren] %s at (%.0f, %.0f) %.1f m/s%s", npc::VehicleSpace::name(a->key).c_str(), a->c.x, a->c.y, glm::length(a->vel), ahead.empty() ? " | nothing ahead" : ahead.c_str());
            }
        }
    }
    jam_meter(S, player_.eye_position());
    // VIBE_JAM_CAM=<dx>,<dy>,<dz>: the eye at that offset from the first hole in the road (a bomb's crater) once there is
    // one, looking at it - pictures of the queue at the hole, the cars going round it, turning, parking (the jam ladder)
    if (static const char* jc = std::getenv("VIBE_JAM_CAM"); jc) {
        static glm::vec3 off = [] { glm::vec3 o(25.0f, 10.0f, 0.0f); std::sscanf(std::getenv("VIBE_JAM_CAM"), "%f,%f,%f", &o.x, &o.y, &o.z); return o; }();
        static bool have = false; static glm::vec3 hole{0.0f};
        if (!have) {
            std::vector<const npc::VBox*> nb;
            S.around(glm::vec2(player_.position.x, player_.position.z), 3000.0f, nb);
            for (const npc::VBox* b : nb) if (npc::vs_sys(b->key) == npc::VSys::Hazard && npc::vs_index(b->key) < 0x800000u) { hole = glm::vec3(b->c.x, b->y, b->c.y); have = true; break; }
        }
        if (have) {
            player_.position = hole + off; player_.velocity = glm::vec3(0.0f);
            const glm::vec3 d = hole - player_.eye_position();
            player_.yaw = std::atan2(d.x, -d.z); player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            prev_player_position_ = player_.position; globe_moved_player_ = true;
        }
    }
    if (!lg) return;
    OverlapLog& L = olog();
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    const int n = S.overlaps(&pairs);
    ++L.frames;
    if (n > 0) ++L.frames_with;
    L.most = std::max(L.most, n);
    std::set<std::pair<uint32_t, uint32_t>> now(pairs.begin(), pairs.end());
    for (const auto& p : now) {
        if (L.now.count(p)) continue;
        const npc::VBox* a = S.get(p.first); const npc::VBox* b = S.get(p.second);
        const bool player = npc::vs_sys(p.first) == npc::VSys::Player || npc::vs_sys(p.second) == npc::VSys::Player;
        ++L.pairs_begun; if (!player) ++L.npc_pairs_begun;
        std::string who;           // (somebody of the NPC world: what he is doing - its view)
        if (npc_ && npc::vs_sys(p.second) == npc::VSys::People && npc::vs_index(p.second) < npc_->state().size()) {
            const npc::View& v = npc_->state()[npc::vs_index(p.second)];
            char wb[96]; std::snprintf(wb, sizeof(wb), " (pose %d, act %d, car %d)", int(v.pose), int(v.act), int(v.car == npc::kNoCar ? -1 : int(v.car))); who = wb;
        }
        if (L.pairs_begun <= 200 && a && b)
            log::infof("[overlap] %s at (%.1f, %.1f) %.1f m/s and %s at (%.1f, %.1f) %.1f m/s overlap by %.2f m%s%s",
                       npc::VehicleSpace::name(p.first).c_str(), a->c.x, a->c.y, glm::length(a->vel), npc::VehicleSpace::name(p.second).c_str(), b->c.x, b->c.y, glm::length(b->vel),
                       -npc::vs_gap(*a, *b), player ? " (a player's car)" : "", who.c_str());
    }
    L.now.swap(now);
    if (L.frames % 600 == 0) {
        int npc_now = 0;
        for (const auto& p : pairs) if (npc::vs_sys(p.first) != npc::VSys::Player && npc::vs_sys(p.second) != npc::VSys::Player) ++npc_now;
        log::infof("[overlap] census: %zu outlines in the space; overlapping now %d (NPC with NPC %d); frames with any %ld of %ld; most at once %d; pairs begun %ld (NPC with NPC %ld)",
                   S.size(), n, npc_now, L.frames_with, L.frames, L.most, L.pairs_begun, L.npc_pairs_begun);
    }
}

}  // namespace vibe

namespace vibe {
// VIBE_LOG_OVERLAP_DRAWN=1 (2026-12-07, the owner: "some cars can ghost through other cars. tow trucks for example"): the
// same check as VIBE_LOG_OVERLAP, on what is DRAWN - the views of every system as they are handed to the cars' models
// (npc_world.cpp, before npc_cars_place), within 250 m of the eye - not on the one space the systems move by. A pair
// that overlaps here and not there is a car shown somewhere else than where it is.
void views_overlap_check(const std::vector<npc::View>& views, glm::vec3 eye) {
    static const bool on = std::getenv("VIBE_LOG_OVERLAP_DRAWN") != nullptr;      // VIBE_LOG_OVERLAP_DRAWN=1: vehicles whose DRAWN outlines overlap (the views, not the space) - every pair as it begins, and a census
    if (!on) return;
    static long frames = 0, frames_with = 0, begun = 0;
    static std::set<std::pair<uint16_t, uint16_t>> was;
    std::vector<size_t> cand;
    for (size_t i = 0; i < views.size(); ++i) {
        const npc::View& v = views[i];
        if (v.kind != npc::Kind::Car || v.hidden || v.pos.y < -1000.0f || glm::distance(v.pos, eye) > 250.0f) continue;
        cand.push_back(i);
    }
    auto box = [&](const npc::View& v) {
        const npc::CarKindInfo& k = npc::kCarKind[npc::car_kind(v.look)];
        return npc::vs_box(v.id, v.pos, v.yaw, k.half_l * npc::kVsBodyL, k.half_w * npc::kVsBodyW, v.speed);
    };
    std::set<std::pair<uint16_t, uint16_t>> now;
    for (size_t a = 0; a < cand.size(); ++a)
        for (size_t b = a + 1; b < cand.size(); ++b) {
            const npc::View& A = views[cand[a]]; const npc::View& B = views[cand[b]];
            if (glm::distance(A.pos, B.pos) > 14.0f) continue;
            const float g = npc::vs_gap(box(A), box(B));
            if (g > -0.10f) continue;
            const std::pair<uint16_t, uint16_t> key(A.id, B.id);
            now.insert(key);
            if (was.count(key)) continue;
            ++begun;
            auto sys = [](uint16_t id) { return id < npc::kMaxAgents ? "traffic/site" : id < npc::kMaxViews ? "commuter" : "medic/quarry/works"; };
            if (begun <= 300)
                log::infof("[overlap] DRAWN: view %d (%s, look %d) at (%.1f, %.1f) %.1f m/s %s and view %d (%s, look %d) at (%.1f, %.1f) %.1f m/s %s overlap by %.2f m, %.0f m from the eye; heights %.2f and %.2f",
                           int(A.id), sys(A.id), int(A.look), A.pos.x, A.pos.z, A.speed, A.pose == npc::Pose::Park ? "parked" : "driving",
                           int(B.id), sys(B.id), int(B.look), B.pos.x, B.pos.z, B.speed, B.pose == npc::Pose::Park ? "parked" : "driving", -g, glm::distance(A.pos, eye), A.pos.y, B.pos.y);
            if (begun <= 300) if (npc::VehicleSpace* S = vspace_ptr()) {      // (and what the one space holds there: its outlines and how far apart they are)
                std::vector<const npc::VBox*> at; S->around(glm::vec2(A.pos.x, A.pos.z), 9.0f, at);
                std::string s;
                for (const npc::VBox* o : at) { if (o->flags & npc::kVsPerson) continue; char w[160]; std::snprintf(w, sizeof(w), " [%s at (%.1f, %.1f) y %.2f, %.1f x %.1f, yaw %.2f]", npc::VehicleSpace::name(o->key).c_str(), o->c.x, o->c.y, o->y, o->hl, o->hw, o->yaw); s += w; }
                for (uint32_t t = 0; t < 2; ++t) if (const npc::VBox* o = S->get(npc::vs_key(npc::VSys::Works, 100u + t))) { char w[160]; std::snprintf(w, sizeof(w), " {recovery truck %u in the space at (%.1f, %.1f) y %.2f, %.1f x %.1f, yaw %.2f}", t, o->c.x, o->c.y, o->y, o->hl, o->hw, o->yaw); s += w; }
                log::infof("[overlap] DRAWN   the space there:%s", s.c_str());
            }
        }
    ++frames; if (!now.empty()) ++frames_with;
    was.swap(now);
    if (frames % 600 == 0) log::infof("[overlap] DRAWN census: frames with any %ld of %ld, pairs begun %ld", frames_with, frames, begun);
}
}  // namespace vibe
