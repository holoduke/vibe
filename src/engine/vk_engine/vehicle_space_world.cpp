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
#include "engine/highway.h"
#include "engine/log.h"
#include "npc/medic.h"
#include "npc/quarry.h"
#include "npc/vehicle_space.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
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
