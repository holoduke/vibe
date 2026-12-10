// A SEAT (2026-12-10; the owner: "the player can sit down on a beach sunbed (lying back) and on a normal chair or bar stool at
// the beach and the bar, with his own character"). The rules - which seats, which one is offered, where the root goes, where
// he stands afterwards - are game/seat_choice.h (tests/test_seat.cpp); the interface the body's clips follow is
// state/player_seat.h (VulkanEngine::player_seat(); another player's: seat_from_net). This file is the game's side:
//
//   THE SEATS     the NPC world's (npc::World::seat_list - every site's "seat" lines: the beach's sunbeds, towels, stools,
//                 chairs and benches, the station's booths and stools, the mall's chairs and benches ...), no list of our own
//   THE PROMPT    on foot within reach of a FREE one, roughly facing it: "SIT" / "LIE DOWN" for the Use key (E, the pad's
//                 button); a talk at hand (talk_offered) takes the key first
//   SITTING       Use: the root goes from where he stands to the seat over the approach (PlayerSeat::phase 0..1 in 1.2 s,
//                 1.8 s onto a sunbed); no walking, no collisions while seated (game_loop.cpp seat_place_player)
//   GETTING UP    Use again, a movement key (let go once since he sat) or a jump: leave_phase 0..1 in 1 s, then he stands at
//                 the first free place beside the seat (no furniture, nobody there)
//   THE CAMERA    first person: the eye low in the seat (the posed head when the body's code gives it: seat_pose_eye), the
//                 look turned to the seat's way during the approach and kept within the neck's turn of it; lying, a little up
//                 and forward. Third person: an orbit round the seated head, short of what is behind him.
//   RESERVATION   the seat he sits on or is offered, and every seat another player sits on: npc::World::set_player_seats (the
//                 host's) - whoever of the NPC world sits there gets up, whoever walks to it thinks again, nobody takes it
//   NETWORK       protocol 53: net::PlayerState::seat / seat_t / the seat's point and way (seat_net)
//
// Hooks: VIBE_TEST_SIT=<frame>[,<kind>[,<x>,<z>]] - the player is put by the nearest free seat (of that kind: chair, stool,
// sunbed, towel; nearest the point x, z when given) 400 frames before and sits down on it at that frame;
// VIBE_TEST_SIT_HOLD=<frames> he gets up that long after he is seated (300); VIBE_TEST_SIT_SHOTS=<tag> pictures
// build/trshot/sit_<tag>_NN_<what>.png of it (with the HUD). VIBE_LOG_SIT=1: the phases and the seats held.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/hud_mode.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/player_seat.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "game/seat_choice.h"
#include "npc/npc.h"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe {

namespace sc = game::seat;

struct VulkanEngine::SeatState {
    PlayerSeat seat;                                  // what player_seat() gives
    std::vector<npc::World::SeatInfo> list;           // the NPC world's seats (read again four times a second)
    float list_age = 1e9f;
    int   offer = -1;                                 // the seat the prompt offers (index of `list`)
    int   held = -1;                                  // the seat sat on
    std::vector<int> mine;                            // the seats this machine held last frame (its own, the remote players')
    sc::Path path;
    glm::vec3 root{0.0f}, leave_from{0.0f}, stand{0.0f}, came_from{0.0f};
    float floor_y = 0.0f, stand_pitch = 0.0f;
    bool  moved_free = false;                         // every movement key let go since he sat down: a press now gets him up
    glm::vec3 pose_eye{0.0f};                         // the posed eye (seat_pose_eye) ...
    uint64_t  pose_eye_frame = ~uint64_t(0);          // ... of this frame
    // the test hook
    int   test_at = -1, test_kind = -2, test_hold = 300, test_seat = -1, test_n = 0;
    bool  test_xz = false;
    glm::vec2 test_p{0.0f};
    std::string test_tag;
    int   sat_frame = -1, half_frame = -1, up_frame = -1, rise_frame = -1;
};

namespace {
bool log_sit() { static const bool on = std::getenv("VIBE_LOG_SIT") != nullptr; return on; }      // VIBE_LOG_SIT=1: sitting down, getting up, the stand place, the seats held for the players
const char* kind_name(int k) { return k == sc::Stool ? "stool" : k == sc::Sunbed ? "sunbed" : k == sc::Towel ? "towel" : "chair"; }
// A seat's top over the floor (the test hook's guess of the floor before the place's colliders are in)
float seat_height(int k) { return k == sc::Stool ? 0.78f : k == sc::Sunbed ? 0.435f : k == sc::Towel ? 0.02f : 0.46f; }
sc::Spot spot_of(const npc::World::SeatInfo& s) { sc::Spot o; o.p = s.p; o.yaw = s.yaw; o.kind = sc::kind_of(s.kind); return o; }
}  // namespace

const PlayerSeat& VulkanEngine::player_seat() const {
    static const PlayerSeat none;
    return seat_ ? seat_->seat : none;
}
void VulkanEngine::seat_pose_eye(glm::vec3 eye) {
    if (!seat_) seat_ = new SeatState();
    seat_->pose_eye = eye; seat_->pose_eye_frame = uint64_t(frame_number_);
}
bool VulkanEngine::seat_busy() const { return seat_ && seat_->seat.active; }
void VulkanEngine::seat_destroy() { delete seat_; seat_ = nullptr; }

// Somebody (an NPC, another player) on or at this place - within r of it on the level, on this floor.
bool VulkanEngine::seat_somebody_at_(glm::vec3 p, float r, float r_player) const {
    const MultiplayerState* mp = net_ ? mp_ : nullptr;
    for (const npc::View& v : npc_views_)
        if (v.kind == npc::Kind::Person && !v.hidden && std::abs(v.pos.y - p.y) < 1.2f && glm::length(glm::vec2(v.pos.x - p.x, v.pos.z - p.z)) < r) return true;
    if (mp)
        for (const MpAvatar& a : mp->avatars) {
            if (!a.id) continue;
            const glm::vec3 feet(a.st.px, a.st.py - game::Player::kHalfExtents.y, a.st.pz);
            if (std::abs(feet.y - p.y) < 1.4f && glm::length(glm::vec2(feet.x - p.x, feet.z - p.z)) < r_player) return true;
            if ((a.st.seat & kSeatOn) && glm::distance(glm::vec3(a.st.seat_x, a.st.seat_y, a.st.seat_z), p) < 0.3f) return true;
        }
    return false;
}

void VulkanEngine::seat_input(InputFrame& in, float dt) {
    if (!seat_) seat_ = new SeatState();
    SeatState& S = *seat_;
    PlayerSeat& P = S.seat;
    dt = glm::clamp(dt, 0.0f, 0.1f);
    const MultiplayerState* mp = net_ ? mp_ : nullptr;
    // ---- the seats: the NPC world's ----
    if (npc_) {
        S.list_age += dt;
        if (S.list_age > 0.25f || S.list.empty()) { npc_->seat_list(S.list); S.list_age = 0.0f; }
    }
    // ---- the test hook ----
    static bool test_read = false;
    if (!test_read) {
        test_read = true;
        if (const char* e = std::getenv("VIBE_TEST_SIT")) {      // VIBE_TEST_SIT=<frame>[,<kind>[,<x>,<z>]]: the player is put by the nearest free seat (of that kind: chair, stool, sunbed, towel; nearest x, z when given) 400 frames before and sits down on it at that frame
            char kind[32] = ""; float x = 0.0f, z = 0.0f;
            const int n = std::sscanf(e, "%d,%31[^,],%f,%f", &S.test_at, kind, &x, &z);
            if (n >= 2) S.test_kind = std::string(kind) == "any" ? -1 : sc::kind_of(kind);
            else S.test_kind = -1;
            if (n >= 4) { S.test_xz = true; S.test_p = glm::vec2(x, z); }
        }
        if (const char* e = std::getenv("VIBE_TEST_SIT_HOLD")) S.test_hold = std::max(1, std::atoi(e));      // VIBE_TEST_SIT_HOLD=<frames>: with VIBE_TEST_SIT, he gets up that many frames after he is seated (300)
        if (const char* e = std::getenv("VIBE_TEST_SIT_SHOTS")) S.test_tag = e;      // VIBE_TEST_SIT_SHOTS=<tag>: pictures build/trshot/sit_<tag>_NN_<what>.png of the test's sitting down and getting up (with the HUD)
    }
    auto shoot = [&](const char* what) {
        if (S.test_tag.empty() || !pending_screenshot_path_.empty()) return;
        char b[256];
        std::snprintf(b, sizeof(b), "build/trshot/sit_%s_%02d_%s.png", S.test_tag.c_str(), ++S.test_n, what);
        pending_screenshot_path_ = b; pending_shot_ui_ = true;
        log::infof("[sit] picture %s", b);
    };
    if (S.test_at > 0 && !S.list.empty()) {
        const int f = int(frame_number_);
        if (f == S.test_at - 400 || f == S.test_at - 30) {
            if (f == S.test_at - 400 || S.test_seat < 0) {
                const glm::vec2 from = S.test_xz ? S.test_p : glm::vec2(player_.position.x, player_.position.z);
                float bd = 1e18f; S.test_seat = -1;
                for (size_t i = 0; i < S.list.size(); ++i) {
                    const int k = sc::kind_of(S.list[i].kind);
                    if (k < 0 || S.list[i].taken || (S.test_kind >= 0 && k != S.test_kind)) continue;
                    const float d = glm::length(glm::vec2(S.list[i].p.x, S.list[i].p.z) - from);
                    if (d < bd) { bd = d; S.test_seat = int(i); }
                }
            }
            if (S.test_seat >= 0) {
                const sc::Spot sp = spot_of(S.list[size_t(S.test_seat)]);
                const float floor = sp.p.y - seat_height(sp.kind);
                const glm::vec3 stand = sc::stand_candidates(sp, floor).front();
                player_.position = stand + glm::vec3(0.0f, game::Player::kHalfExtents.y + 0.05f, 0.0f);
                player_.velocity = glm::vec3(0.0f); prev_player_position_ = player_.position;
                const glm::vec3 to = sp.p - stand;
                player_.yaw = std::atan2(to.x, -to.z); player_.pitch = -0.25f;
                log::infof("[sit] test: by the %s at (%.2f, %.2f, %.2f), seat %d, its way %.2f rad", kind_name(sp.kind), double(sp.p.x), double(sp.p.y), double(sp.p.z), S.test_seat, double(sp.yaw));
            } else if (f == S.test_at - 400) log::error("[sit] test: no free seat of that kind");
        }
        if (f == S.test_at - 8 && P.active == false) shoot("approach");
        if (f == S.test_at && S.test_seat >= 0 && !P.active) { S.offer = S.test_seat; if (!seat_use()) log::error("[sit] test: could not sit down"); }
        if (P.active && !P.leaving && P.phase >= 0.5f && S.half_frame < 0) { S.half_frame = f; shoot("sitting"); }
        if (P.active && !P.leaving && P.phase >= 1.0f && S.sat_frame < 0) S.sat_frame = f;
        if (S.sat_frame >= 0 && f == S.sat_frame + 60) shoot("seated");
        if (S.sat_frame >= 0 && f == S.sat_frame + S.test_hold && P.active && !P.leaving) { seat_get_up_("the test"); S.rise_frame = f; }
        if (S.rise_frame >= 0 && f == S.rise_frame + 25) shoot("rising");
        if (S.rise_frame >= 0 && !P.active && S.up_frame < 0) S.up_frame = f;
        if (S.up_frame >= 0 && f == S.up_frame + 40) shoot("up");
    }
    // ---- seated: the keys, the phases ----
    if (P.active) {
        const bool move = in.fwd || in.back || in.left || in.right || std::abs(in.move_x) > 0.5f || std::abs(in.move_y) > 0.5f;
        if (!move && !in.jump) S.moved_free = true;
        if (S.moved_free && (move || in.jump) && !P.leaving && !talk_active()) seat_get_up_(in.jump ? "a jump" : "a movement key");
        in.fwd = in.back = in.left = in.right = in.jump = in.sprint = in.crawl = false;       // (nothing walks him off the seat: the root is ours)
        in.move_x = in.move_y = 0.0f;
        if (!P.leaving) {
            P.phase = std::min(1.0f, P.phase + dt / sc::sit_time(P.kind));
            S.root = sc::approach_root(S.path, P.phase);
        } else {
            P.leave_phase = std::min(1.0f, P.leave_phase + dt / sc::kLeaveTime);
            S.root = sc::leave_root(S.leave_from, S.stand, P.leave_phase);
            if (P.leave_phase >= 1.0f) {
                P = PlayerSeat{};
                S.held = -1;
                player_.position = S.stand + glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
                player_.velocity = glm::vec3(0.0f); prev_player_position_ = player_.position;
                player_.on_ground = true;
                if (log_sit()) log::infof("[sit] up: stands at (%.2f, %.2f, %.2f)", double(S.stand.x), double(S.stand.y), double(S.stand.z));
            }
        }
    }
    // ---- the seat the prompt offers: free, within reach, roughly ahead; a talk at hand first ----
    if (!(S.test_at > 0 && int(frame_number_) == S.test_at)) S.offer = -1;
    const bool can = !P.active && state_ == State::Playing && hud_mode() == HudMode::OnFoot && !jeep_driving() && jeep_ride_ < 0 && !pilot_flying() &&
                     !car_entry_busy() && !sleep_busy() && !fly_mode_ && !terrain_edit_mode_ && !talk_active() && !player_swimming_ && player_.on_ground;
    if (can && S.offer < 0 && !S.list.empty() && !talk_offered()) {
        const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
        std::vector<sc::Spot> spots; std::vector<int> idx;
        for (size_t i = 0; i < S.list.size(); ++i) {
            const npc::World::SeatInfo& s = S.list[i];
            if (std::abs(s.p.x - feet.x) > 3.0f || std::abs(s.p.z - feet.z) > 3.0f) continue;
            sc::Spot sp = spot_of(s);
            if (sp.kind < 0) continue;
            const bool held_here = std::find(S.mine.begin(), S.mine.end(), int(i)) != S.mine.end();
            sp.free = !s.taken && !(s.player && !held_here) && !seat_somebody_at_(s.p, 0.42f, 0.45f);
            spots.push_back(sp); idx.push_back(int(i));
        }
        const int c = sc::choose(spots, feet, player_.forward());
        if (c >= 0) S.offer = idx[size_t(c)];
    }
    // ---- the seats held for the players (the host's): his own - sat on or offered while he stands by it - and the others' ----
    if (npc_ && !npc_->replica()) {
        std::vector<int> held;
        if (P.active && S.held >= 0) held.push_back(S.held);
        else if (S.offer >= 0 && glm::length(glm::vec2(player_.velocity.x, player_.velocity.z)) < 1.5f) held.push_back(S.offer);
        if (mp)
            for (const MpAvatar& a : mp->avatars) {
                if (!a.id || !(a.st.seat & kSeatOn)) continue;
                const glm::vec3 at(a.st.seat_x, a.st.seat_y, a.st.seat_z);
                int best = -1; float bd = 0.3f;
                for (size_t i = 0; i < S.list.size(); ++i) { const float d = glm::distance(S.list[i].p, at); if (d < bd) { bd = d; best = int(i); } }
                if (best >= 0) held.push_back(best);
            }
        if (held != S.mine || !held.empty()) {
            const int n = npc_->set_player_seats(held);
            if (log_sit() && (n > 0 || held != S.mine)) log::infof("[sit] seats held for the players: %zu (%d asked to leave one)", held.size(), n);
        }
        S.mine = held;
    } else S.mine.clear();
}

bool VulkanEngine::seat_use() {
    if (!seat_ || state_ != State::Playing) return false;
    SeatState& S = *seat_;
    PlayerSeat& P = S.seat;
    if (P.active) {
        if (!P.leaving) seat_get_up_("E");
        return true;                                 // (getting up already: the key is spent on it)
    }
    if (S.offer < 0 || size_t(S.offer) >= S.list.size()) return false;
    const npc::World::SeatInfo& s = S.list[size_t(S.offer)];
    const sc::Spot sp = spot_of(s);
    if (sp.kind < 0) return false;
    S.held = S.offer;
    P = PlayerSeat{};
    P.active = true; P.kind = sp.kind; P.seat_pos = s.p; P.seat_yaw = s.yaw;
    const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
    S.floor_y = feet.y; S.came_from = feet;
    S.path.from = feet; S.path.from_yaw = player_.yaw;
    S.path.to = sc::seated_root(sp, S.floor_y); S.path.to_yaw = s.yaw;
    S.root = feet; S.stand_pitch = player_.pitch;
    S.moved_free = false;
    holstered_ = true; flashlight_on_ = false;       // (empty hands to sit down; 1 / 2 / 3 take one again once he is up)
    log::infof("[sit] %s on the %s at (%.2f, %.2f, %.2f), %.2f m from where he stood", sc::lying(sp.kind) ? "lies down" : "sits down", kind_name(sp.kind),
               double(s.p.x), double(s.p.y), double(s.p.z), double(glm::length(glm::vec2(s.p.x - feet.x, s.p.z - feet.z))));
    return true;
}

// Up: where he will stand - the first free place beside the seat (game/seat_choice.h stand_spot) - and the getting up begins.
void VulkanEngine::seat_get_up_(const char* why) {
    SeatState& S = *seat_;
    PlayerSeat& P = S.seat;
    sc::Spot sp; sp.p = P.seat_pos; sp.yaw = P.seat_yaw; sp.kind = P.kind;
    rebuild_tick_aabbs();
    auto free = [&](glm::vec3 feet) {
        const glm::vec3 c = feet + glm::vec3(0.0f, game::Player::kHalfExtents.y + 0.04f, 0.0f);
        const collision::AABB me{ c - game::Player::kHalfExtents + glm::vec3(0.02f), c + game::Player::kHalfExtents - glm::vec3(0.02f) };
        for (const collision::AABB& b : tick_aabbs_) if (collision::aabb_overlap(me, b)) return false;      // (furniture, a wall, a car)
        if (sample_terrain_height(feet.x, feet.z) > feet.y + 0.35f) return false;                             // (in a bank of sand)
        return !seat_somebody_at_(feet, 0.55f, 0.6f);                                       // (nobody stands or sits there)
    };
    bool found = false;
    S.stand = sc::stand_spot(sp, S.floor_y, S.came_from, free, &found);
    S.stand.y = std::max(S.stand.y, sample_terrain_height(S.stand.x, S.stand.z));
    S.leave_from = S.root;
    P.leaving = true; P.leave_phase = 0.0f;
    log::infof("[sit] gets up (%s); stands at (%.2f, %.2f, %.2f)%s", why, double(S.stand.x), double(S.stand.y), double(S.stand.z),
               found ? "" : " - nothing beside the seat was free: where he came from");
}

// Each physics tick while on a seat: the root where the phases put it; turned to the seat's way during the approach.
void VulkanEngine::seat_place_player() {
    if (!seat_busy()) return;
    SeatState& S = *seat_;
    const PlayerSeat& P = S.seat;
    player_.position = S.root + glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
    player_.velocity = glm::vec3(0.0f);
    player_.on_ground = true;
    player_.crouch_factor = 0.0f;
    player_.step_smooth_offset = player_.step_smooth_vel = player_.step_smooth_prev = 0.0f;
    if (!P.leaving && P.phase < 1.0f) {
        player_.yaw = sc::approach_yaw(S.path, P.phase);
        if (sc::lying(P.kind)) player_.pitch = glm::mix(S.stand_pitch, sc::settle_pitch(P.kind, S.stand_pitch), sc::smooth(0.4f, 1.0f, P.phase));
    } else if (!P.leaving && !tps_active()) {
        // (seated, first person: the look within the neck's and the trunk's turn of the seat's way)
        const float lim = sc::look_limit(P.kind);
        const float d = sc::angle_lerp(P.seat_yaw, player_.yaw, 1.0f) - P.seat_yaw;
        if (std::abs(d) > lim) player_.yaw = P.seat_yaw + (d > 0.0f ? lim : -lim);
    }
}

// The camera: first person the eye low in the seat (the posed head when there is one), third person an orbit round him.
bool VulkanEngine::seat_view(glm::vec3& eye, glm::mat4& view, bool tps) {
    if (!seat_busy()) return false;
    SeatState& S = *seat_;
    const PlayerSeat& P = S.seat;
    sc::Spot sp; sp.p = P.seat_pos; sp.yaw = P.seat_yaw; sp.kind = P.kind;
    const float k = sc::down(P.phase, P.leaving, P.leave_phase);
    const bool posed = S.pose_eye_frame + 1 >= uint64_t(frame_number_) && S.pose_eye_frame != ~uint64_t(0);
    const glm::vec3 stand_eye = player_.eye_position();      // (the caller has the drawn position in place)
    const glm::vec3 head = posed ? S.pose_eye : glm::mix(stand_eye, sc::seated_eye(sp), k);
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    if (!tps) {
        eye = head;
        view = glm::lookAt(eye, eye + player_.forward(), up);
        return true;
    }
    // Third person: round the head, at the look's yaw; a little above it, not under the seat; short of what stands behind him
    // (a parasol's pole, the bar's counter, a wall). Low enough to stay under a parasol's canopy.
    const glm::vec3 fl(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw));
    const float el = glm::clamp(0.22f - player_.pitch, -0.05f, 0.32f);
    const glm::vec3 dir = glm::normalize(-fl * std::cos(el) + up * std::sin(el));
    const glm::vec3 pivot = head - up * 0.08f;
    float len = 2.3f;
    if (const PhysicsWorld* ph = physics_.get()) { const PhysicsWorld::RayHit h = ph->raycast(pivot, dir, len); if (h.hit) len = std::min(len, h.distance); }
    const glm::vec3 far_end = pivot + dir * len;
    for (size_t i = 0; i < std::min(tick_static_count_, tick_aabbs_.size()); ++i) {
        float t;
        if (collision::segment_aabb(pivot, far_end, tick_aabbs_[i].min, tick_aabbs_[i].max, t) && t > 0.0f) len = std::min(len, t * len);
    }
    len = std::max(0.35f, len - 0.2f);
    eye = pivot + dir * len;
    eye.y = std::max(eye.y, sample_terrain_height(eye.x, eye.z) + 0.25f);
    view = glm::lookAt(eye, pivot + fl * 0.35f, up);
    return true;
}

// First person while he is down in the seat and no seated pose is drawn: the standing body round a seated eye is not shown.
void VulkanEngine::seat_after_body() {
    if (!seat_busy() || tps_active()) return;
    const SeatState& S = *seat_;
    const bool posed = S.pose_eye_frame + 1 >= uint64_t(frame_number_) && S.pose_eye_frame != ~uint64_t(0);
    if (!posed && sc::down(S.seat.phase, S.seat.leaving, S.seat.leave_phase) > 0.2f) body_drawn_ = false;
}

void VulkanEngine::seat_net(net::PlayerState& ls) const {
    if (!seat_busy()) return;
    const PlayerSeat& P = seat_->seat;
    ls.seat = uint8_t(kSeatOn | (P.leaving ? kSeatLeaving : 0) | (uint8_t(P.kind) & kSeatKindMask));
    ls.seat_t = P.leaving ? P.leave_phase : P.phase;
    ls.seat_x = P.seat_pos.x; ls.seat_y = P.seat_pos.y; ls.seat_z = P.seat_pos.z;
    ls.seat_yaw = P.seat_yaw;
}

// The prompt at a free seat; "GET UP" while seated.
void VulkanEngine::seat_hud() {
    if (!seat_ || state_ != State::Playing) return;
    const SeatState& S = *seat_;
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y, s = hud::scale(H);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    const std::string key = bind_label(Action::Use);
    if (!S.seat.active) {
        if (S.offer >= 0 && size_t(S.offer) < S.list.size())
            hud::key_prompt(dl, fs, s, W * 0.5f, H * 0.62f, key.c_str(), sc::lying(sc::kind_of(S.list[size_t(S.offer)].kind)) ? "LIE DOWN" : "SIT");
        return;
    }
    if (!S.seat.leaving && S.seat.phase >= 1.0f) hud::key_prompt(dl, fs, s, W * 0.5f, H * 0.84f, key.c_str(), "GET UP");
}

}  // namespace vibe
