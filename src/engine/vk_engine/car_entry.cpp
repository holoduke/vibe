// GETTING INTO AND OUT OF A CAR, the engine's side (2026-11-27; the sequence as numbers: engine/car_entry.h;
// the kinds' numbers: npc/car_handling.h kCarEntry; docs/ARCHITECTURE.md "Getting in and out").
//
// Until now the use key put the player in the seat at once and the driver's door swung open afterwards.
// Now: a walk to the door (the driver's; the other one and along the seat when the driver's is blocked
// or the player stands on that side), the hand on the handle, the door swung by it, round its edge, the
// step in (the cooked clip car_enter, its hips carried to this car's seat; a hand on the roof's edge of a
// low car, the grab handle of a high one), the door pulled shut, the hands to the wheel - and back out.
//
//   the body     posed from the plan's moment (car_entry_pose): walking (motion matching, moved along
//                the plan's path), the clip (warped), or the seat pose; the hands by the hold layer on
//                the handle, the door's pull, the roof's edge, the grab handle - where they really are.
//   the door     driven by the plan's hand (JeepState::door_drive; jeep_place draws it), left to itself
//                after.
//   the camera   the eye in the body's head (last frame's), the view eased toward what the plan looks
//                at; from the view before (the chase view or the seat's) and into the one after.
//   the controls none while it runs; the car cannot be driven until the hands are on the wheel. The use
//                key again, or a shot that strikes, makes it three times quicker.
//   the network  Event::CarEntry when it begins (protocol 16): the others play the same plan for that
//                player's body and that car's door.
// Not for a car on its side or roof (in or out at once, as before), nor when killed at the wheel or the
// car is taken over (jeep_use(true)). Hooks: VIBE_LOG_ENTRY=1 (each phase as it begins, the car's
// measures), VIBE_NO_ENTRY=1 (in and out at once, as before), VIBE_TEST_ENTRY_AT=<s> (the run held at
// that moment - for a picture), VIBE_TEST_ENTRY_CAM=<x>,<y>,<z> (the camera held there in the car's
// frame, looking at the body - a picture from outside), VIBE_TEST_ENTRY_SIDE=1 (the passenger's door).
#include "engine/vk_engine/internal.h"
#include "anim/character_animator.h"
#include "engine/vk_engine/state/car_entry.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/car_entry.h"
#include "engine/net/net.h"
#include "engine/net/net_anim.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>

namespace vibe {

namespace {
bool g_log() { static const bool l = std::getenv("VIBE_LOG_ENTRY") != nullptr; return l; }
float car_yaw(const glm::mat4& B) { const glm::vec3 f = -glm::vec3(B[2]); return std::atan2(f.x, -f.z); }
glm::vec3 to_car(const glm::mat4& B, glm::vec3 w) { return glm::vec3(glm::inverse(B) * glm::vec4(w, 1.0f)); }

// THE CLIPS (2026-11-28: made for this by the motion generator, docs/animation/actions.md "Getting in and
// out, round two"): one each way per variant - a low seat (dropped into, legs swung in after), a high cab
// (a foot up, a hand above, climbed into), the others; the old car_enter / car_exit when the cooked set
// has not got them. The NPCs keep car_enter / car_exit.
const char* entry_clip_name(int variant, bool enter) {
    const car_entry::Variant v = car_entry::Variant(variant);
    if (v == car_entry::Variant::Low) return enter ? "car_in_low" : "car_out_low";
    if (v == car_entry::Variant::High || v == car_entry::Variant::Climb) return enter ? "car_in_high" : "car_out_high";
    return enter ? "car_in" : "car_out";
}
anim::ClipId entry_clip(const anim::IAnimationRuntime& art, int variant, bool enter) {
    const anim::ClipId c = art.find_clip(entry_clip_name(variant, enter));
    return c >= 0 ? c : art.find_clip(enter ? "car_enter" : "car_exit");
}
// How far a clip turns the body from its first frame to its last (radians, + to the right; the model faces
// -z). Measured once per clip from its root's motion.
float clip_turn(const anim::IAnimationRuntime& art, anim::ClipId c) {
    static std::unique_ptr<anim::EvalContext> ctx;
    static std::vector<std::pair<anim::ClipId, float>> seen;
    if (c < 0) return 0.0f;
    for (const auto& s : seen) if (s.first == c) return s.second;
    if (!ctx) ctx = art.create_context(1);
    const float last = std::max(art.clip(c).duration - 1e-3f, 0.0f);
    const anim::Transform m = art.root_motion(*ctx, c, 0.0f, last);
    const glm::vec3 f = m.r * glm::vec3(0.0f, 0.0f, -1.0f);
    const float y = std::atan2(f.x, -f.z);
    seen.push_back({ c, std::isfinite(y) ? y : 0.0f });
    return seen.back().second;
}
// The plan's turns from the clips this car's variant plays (mirrored for the right door).
void entry_turns(const anim::IAnimationRuntime& art, car_entry::Geom& g) {
    const float m = g.side > 0.0f ? -1.0f : 1.0f;
    g.in_yaw0 = std::clamp(-m * clip_turn(art, entry_clip(art, int(g.variant), true)), -1.4f, 1.4f);
    g.out_yaw1 = std::clamp(m * clip_turn(art, entry_clip(art, int(g.variant), false)), -1.4f, 1.4f);
}
}  // namespace

// The car's measures for the plan (its frame): the door on that side as cut out of its body, the seat,
// the roof; the kind's variant, handle and times.
template <class JS>      // (VulkanEngine::JeepState: a private name, deduced)
static car_entry::Geom entry_geom(const JS& J, float side, bool door_gone, bool slide) {
    car_entry::Geom g;
    g.side = side;
    const int sd = side < 0.0f ? 0 : 1, p = 1 + sd;
    g.door = J.n_door[sd] > 0 && !door_gone && J.entry_variant != 0;
    float roof = 0.0f, hull = 0.0f;
    for (const auto& b : J.boxes) { roof = std::max(roof, b.center.y + b.half_extents.y); hull = std::max(hull, std::abs(b.center.x) + b.half_extents.x); }
    g.roof = roof > 0.5f ? roof : 1.4f;
    g.hip = J.hip;
    if (side > 0.0f) g.hip.x = -J.hip.x;                  // (the seat on that side)
    if (g.door) {
        g.x_out = side < 0.0f ? -J.piece_lo[p].x : J.piece_hi[p].x;
        g.z_hinge = J.door_hinge[sd].z; g.z_latch = J.piece_hi[p].z;
        g.sill = J.piece_lo[p].y; g.top = std::min(J.piece_hi[p].y, g.roof - 0.05f);
    } else {
        g.x_out = hull > 0.3f ? hull : 0.9f;
        g.z_hinge = J.hip.z - 0.9f; g.z_latch = J.hip.z + 0.4f;
        g.sill = std::max(0.2f, J.hip.y - 0.25f); g.top = g.roof - 0.1f;
    }
    g.open_rad = J.door_open_rad;
    g.variant = car_entry::Variant(std::clamp(J.entry_variant, 0, 4));
    g.handle_up = J.entry_handle_up > 0.0f ? J.entry_handle_up : 0.55f;
    g.t_in = J.entry_t_in;
    g.slide = slide;
    return g;
}

bool VulkanEngine::car_entry_busy() const { return centry_ && centry_->local.active; }

void VulkanEngine::car_entry_hurry() { if (centry_ && centry_->local.active) centry_->local.rate = 3.0f; }

bool VulkanEngine::car_entry_begin(JeepState& J, bool enter) {
    if (!centry_ || std::getenv("VIBE_NO_ENTRY") || !J.posed || !anim_set_.ok()) return false;
    const glm::mat4& B = J.st.body;
    if (B[1].y < 0.6f) return false;                       // (on its side or roof: in or out at once, as before)
    auto lost = [&](int piece) {
        if (!cdmg_) return false;
        const auto it = cdmg_->cars.find(&J);
        return it != cdmg_->cars.end() && (it->second->st.lost & (1u << piece)) != 0;
    };
    // IS A DOOR BLOCKED: where the body stands to step in, and where the door swings, inside a wall, a
    // building's box or another car, or the ground there well over the car's floor
    auto blocked = [&](float side) {
        const car_entry::Geom g = entry_geom(J, side, lost(side < 0.0f ? 1 : 2), false);
        std::vector<glm::vec3> pts{ car_entry::step_in_point(g) + glm::vec3(0.0f, 0.9f, 0.0f) };
        if (g.door) { pts.push_back(car_entry::handle(g, 1.0f, false)); pts.push_back(car_entry::handle(g, 0.6f, false)); }
        for (glm::vec3& q : pts) q = glm::vec3(B * glm::vec4(q, 1.0f));
        const float floor = glm::vec3(B * glm::vec4(0.0f, 0.0f, g.hip.z, 1.0f)).y;
        for (const glm::vec3& q : pts) {
            if (world_ground_height(q.x, q.z, rt_.water_level, 7) > floor + 0.7f) return true;
            for (const std::vector<collision::AABB>* set : { static_cast<const std::vector<collision::AABB>*>(&world_.aabbs), &pkg_colliders() })
                for (const auto& a : *set)
                    if (q.x > a.min.x && q.x < a.max.x && q.y > a.min.y && q.y < a.max.y && q.z > a.min.z && q.z < a.max.z) return true;
            for (const JeepState* c : jeep_all_) {
                if (c == &J || !c->posed) continue;
                const glm::vec3 l = to_car(c->st.body, q);
                for (const auto& b : c->boxes)
                    if (glm::all(glm::lessThan(glm::abs(l - b.center), b.half_extents + glm::vec3(0.05f)))) return true;
            }
        }
        return false;
    };
    float side = -1.0f;
    bool slide = false;
    if (enter) {
        const glm::vec3 me = to_car(B, player_.position);
        const bool other_side = me.x > 0.35f || std::getenv("VIBE_TEST_ENTRY_SIDE") != nullptr;
        if (other_side || blocked(-1.0f)) {
            if (blocked(1.0f)) return false;               // (both blocked: in at once, as before)
            side = 1.0f; slide = true;
        }
    } else if (blocked(-1.0f)) return false;               // (out at once, on the other side if need be)
    car_entry::Geom g = entry_geom(J, side, lost(side < 0.0f ? 1 : 2), slide);
    entry_turns(*anim_set_.runtime, g);
    CarEntryState::Run& r = centry_->local;
    r = CarEntryState::Run{};
    r.active = true; r.car = &J; r.t = 0.0f; r.rate = 1.0f;
    for (size_t i = 0; i < jeep_all_.size(); ++i) if (jeep_all_[i] == &J) r.car_index = int(i);
    const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
    const float yaw_rel = std::remainder(player_.yaw - car_yaw(B), 6.2831853f);
    r.plan = enter ? car_entry::plan_enter(g, to_car(B, feet), yaw_rel) : car_entry::plan_exit(g);
    centry_->start_eye = centry_->eye = player_.eye_position();
    centry_->yaw = player_.yaw; centry_->pitch = player_.pitch;
    centry_->head_ok = false;
    centry_->hit_seen = body_hit_seq_;
    if (!enter) {
        // out: the car is left with the handbrake on (jeep_use's old way), the seat's view let go
        J.driving = false; J.was_driving = false;          // (not the door's old "stands open a moment")
        J.burnout = false;
        physics_->vehicle_burnout(false);
        physics_->vehicle_input(0.0f, 0.0f, 0.0f, 1.0f);
    }
    if (net_ && r.car_index >= 0) {
        net::Event e{};
        e.kind = net::Event::CarEntry; e.from = net_->id();
        e.to = uint32_t(r.car_index) | (side > 0.0f ? 1u << 8 : 0u) | (enter ? 0u : 1u << 9) | (slide ? 1u << 10 : 0u) |
               (uint32_t(J.net_key) << 16);      // (protocol 37: the car by its key - the number is a hint: net_state.h car_index_for)
        e.a[0] = r.plan.from.x; e.a[1] = r.plan.from.y; e.a[2] = r.plan.from.z; e.b[0] = r.plan.from_yaw;
        net_->send_event(e);
    }
    if (g_log())
        log::infof("[entry] %s %s by the %s door%s: %.2f s; door %s (hinge z %.2f, latch z %.2f, sill %.2f, top %.2f, out %.2f, opens %.0f deg), seat (%.2f, %.2f, %.2f), roof %.2f, variant %d (clips %s, %s: begins turned %.0f deg, ends %.0f)",
                   enter ? "into" : "out of", J.dir.c_str(), side < 0.0f ? "left" : "right", slide ? " and along" : "", double(r.plan.total),
                   g.door ? "yes" : "no", double(g.z_hinge), double(g.z_latch), double(g.sill), double(g.top), double(g.x_out), double(glm::degrees(g.open_rad)),
                   double(g.hip.x), double(g.hip.y), double(g.hip.z), double(g.roof), int(g.variant), entry_clip_name(int(g.variant), true), entry_clip_name(int(g.variant), false), double(glm::degrees(g.in_yaw0)), double(glm::degrees(g.out_yaw1)));
    return true;
}

void VulkanEngine::car_entry_event(const net::Event& e) {
    if (!centry_ || e.kind != net::Event::CarEntry) return;
    const int car = net::car_index_for(uint16_t(e.to >> 16), int(e.to & 0xFF), int(jeep_all_.size()), [&](int i) { return jeep_all_[size_t(i)]->net_key; });
    if (car < 0) return;      // (no car here with that key: nobody is played getting into another one)
    JeepState& J = *jeep_all_[size_t(car)];
    const float side = (e.to & (1u << 8)) ? 1.0f : -1.0f;
    const bool enter = (e.to & (1u << 9)) == 0, slide = (e.to & (1u << 10)) != 0;
    bool gone = false;
    if (cdmg_) { const auto it = cdmg_->cars.find(&J); gone = it != cdmg_->cars.end() && (it->second->st.lost & (1u << (side < 0.0f ? 1 : 2))) != 0; }
    car_entry::Geom g = entry_geom(J, side, gone, slide);
    if (anim_set_.ok()) entry_turns(*anim_set_.runtime, g);
    CarEntryState::Run r;
    r.active = true; r.car = &J; r.car_index = car;
    const glm::vec3 from(e.a[0], e.a[1], e.a[2]);
    for (float f : { e.a[0], e.a[1], e.a[2], e.b[0] }) if (!std::isfinite(f) || std::abs(f) > 100.0f) return;
    r.plan = enter ? car_entry::plan_enter(g, from, e.b[0]) : car_entry::plan_exit(g);
    centry_->remote[e.from] = r;
    if (g_log()) log::infof("[entry] player %u begins to get %s %s", e.from, enter ? "into" : "out of", J.dir.c_str());
}

// A run on: the door, and its end. `local`: the camera too.
void VulkanEngine::car_entry_tick(float dt) {
    if (!centry_) return;
    CarEntryState& X = *centry_;
    // (held at a moment for a picture)
    static const float kHold = std::getenv("VIBE_TEST_ENTRY_AT") ? float(std::atof(std::getenv("VIBE_TEST_ENTRY_AT"))) : -1.0f;
    auto step = [&](CarEntryState::Run& r) {
        if (kHold >= 0.0f && r.t >= kHold) return;
        r.t = std::min(r.t + dt * r.rate, r.plan.total + 1e-3f);
        if (kHold >= 0.0f) r.t = std::min(r.t, kHold);
    };
    auto door = [&](CarEntryState::Run& r, const car_entry::Frame& f) {
        const int sd = r.plan.g.side < 0.0f ? 0 : 1;
        r.car->door_drive[sd] = f.door;
        r.car->door_drive[1 - sd] = -1.0f;
    };
    // ---- the others' runs
    for (auto it = X.remote.begin(); it != X.remote.end();) {
        CarEntryState::Run& r = it->second;
        step(r);
        const car_entry::Frame f = car_entry::at(r.plan, r.t);
        door(r, f);
        if (r.t >= r.plan.total) { r.car->door_drive[0] = r.car->door_drive[1] = -1.0f; it = X.remote.erase(it); } else ++it;
    }
    CarEntryState::Run& r = X.local;
    if (!r.active) return;
    if (!r.car || !r.car->posed || (r.plan.enter && r.car->driving)) { if (r.car) r.car->door_drive[0] = r.car->door_drive[1] = -1.0f; r = CarEntryState::Run{}; return; }
    if (body_hit_seq_ != X.hit_seen) { X.hit_seen = body_hit_seq_; r.rate = std::max(r.rate, 3.0f); }      // (under fire: quicker)
    step(r);
    JeepState& J = *r.car;
    const glm::mat4& B = J.st.body;
    const car_entry::Frame f = car_entry::at(r.plan, r.t);
    door(r, f);
    if (g_log() && f.phase != r.logged) { r.logged = f.phase; log::infof("[entry] %.2f s: %s", double(r.t), car_entry::phase_name(f.phase)); }
    // THE CAMERA: in the head, looking where the plan looks; eased in from the view before over the
    // first 0.35 s (in: the eye on foot; out: the chase or seat view's)
    {
        const glm::vec3 fwd(std::sin(car_yaw(B) + f.yaw), 0.0f, -std::cos(car_yaw(B) + f.yaw));
        glm::vec3 want = X.head_ok ? X.head + fwd * 0.10f + glm::vec3(0.0f, 0.07f, 0.0f) : X.eye;
        const float k_in = glm::smoothstep(0.0f, 0.35f, r.t);
        want = glm::mix(X.start_eye, want, k_in);
        // (2026-12-03: getting in ends at this car's own driver's eye - state/jeep.h seat_eye, where the seat
        //  view is - not wherever the posed head is: over the last 0.45 s the eye goes there, so nothing jumps
        //  when the seat view takes over and the view from the seat is not from the chest)
        if (r.plan.enter)
            want = glm::mix(want, glm::vec3(B * glm::vec4(J.seat_eye(), 1.0f)), glm::smoothstep(r.plan.total - 0.45f, r.plan.total - 0.05f, r.t));
        X.eye = glm::mix(X.eye, want, 1.0f - std::exp(-dt * 30.0f));
        const glm::vec3 look = glm::vec3(B * glm::vec4(f.look, 1.0f)) - X.eye;
        float wy = X.yaw, wp = X.pitch;
        if (glm::length(look) > 0.05f) { const glm::vec3 d = glm::normalize(look); wy = std::atan2(d.x, -d.z); wp = std::asin(glm::clamp(d.y, -1.0f, 1.0f)); }
        const float ease = 1.0f - std::exp(-dt * 7.0f);
        X.yaw += std::remainder(wy - X.yaw, 6.2831853f) * ease;
        X.pitch += (glm::clamp(wp, -1.2f, 1.2f) - X.pitch) * ease;
        glm::vec3 eye = X.eye;
        float yaw = X.yaw, pitch = X.pitch;
        // (VIBE_TEST_ENTRY_CAM: from outside, at a place in the car's frame, at the body's middle)
        if (static const char* tc = std::getenv("VIBE_TEST_ENTRY_CAM"); tc) {
            glm::vec3 o(-3.0f, 1.6f, 1.5f); std::sscanf(tc, "%f,%f,%f", &o.x, &o.y, &o.z);
            eye = glm::vec3(B * glm::vec4(o, 1.0f));
            const glm::vec3 at = X.head_ok ? X.head - glm::vec3(0.0f, 0.5f, 0.0f) : glm::vec3(B[3]);
            const glm::vec3 d = glm::normalize(at - eye);
            yaw = std::atan2(d.x, -d.z); pitch = std::asin(glm::clamp(d.y, -1.0f, 1.0f));
        }
        player_.yaw = yaw; player_.pitch = pitch;
        player_.position = eye - (player_.eye_position() - player_.position);
        player_.velocity = glm::vec3(0.0f);
        player_.on_ground = true;
        prev_player_position_ = player_.position;
    }
    if (r.t < r.plan.total || kHold >= 0.0f) return;
    // ---- the end
    J.door_drive[0] = J.door_drive[1] = -1.0f;
    if (r.plan.enter) {
        J.driving = true; J.was_driving = true;            // (not the door's "stands open a moment": it was shut by hand)
        J.net_mine = true;
        J.look_idle = 10.0f;
        fly_mode_ = false;
        // the view after: the seat's eye is where the head was; the chase view starts from the head
        // and goes out to its place behind (jeep_after_sim follows it from there)
        J.cam_init = true;
        J.cam_pos = X.eye;
        const glm::vec3 cf = -glm::vec3(B[2]);
        const glm::vec2 h(cf.x, cf.z);
        J.cam_head = glm::length(h) > 1e-3f ? glm::normalize(h) : glm::vec2(0.0f, -1.0f);
        J.cam_yaw = car_yaw(B); J.orbit_yaw = J.orbit_pitch = 0.0f;
        J.cockpit_yaw = J.cockpit_pitch = 0.0f;
    } else {
        // on foot where the plan ends, the view as it was
        const glm::vec3 feet(B * glm::vec4(f.feet, 1.0f));
        player_.position = feet + glm::vec3(0.0f, game::Player::kHalfExtents.y + 0.02f, 0.0f);
        player_.velocity = glm::vec3(0.0f);
        prev_player_position_ = player_.position;
    }
    if (g_log()) log::infof("[entry] %s %s after %.2f s", r.plan.enter ? "in" : "out of", J.dir.c_str(), double(r.t));
    r = CarEntryState::Run{};
}

// The body of somebody getting in or out (0: the local player) as the plan has it now.
bool VulkanEngine::car_entry_pose(uint32_t who, anim::CharacterAnimationInput& in, glm::mat4& model) {
    if (!centry_ || !anim_set_.ok()) return false;
    CarEntryState::Run* rp = nullptr;
    if (who == 0) { if (centry_->local.active) rp = &centry_->local; }
    else if (auto it = centry_->remote.find(who); it != centry_->remote.end()) rp = &it->second;
    if (!rp || !rp->car || !rp->car->posed) return false;
    CarEntryState::Run& r = *rp;
    const JeepState& J = *r.car;
    const glm::mat4& B = J.st.body;
    const car_entry::Plan& P = r.plan;
    const car_entry::Frame f = car_entry::at(P, r.t);
    const anim::IAnimationRuntime& art = *anim_set_.runtime;
    in.held = anim::HeldItem::None;
    in.aiming = false; in.carry = 0.0f; in.crouch = 0.0f; in.wants_jump = false;
    in.first_person = false; in.dying = 0.0f; in.swimming = false; in.grounded = true;
    in.desired_velocity = glm::vec3(0.0f);
    if (f.seated) {
        glm::mat4 hip_d; glm::vec3 hl, hr; float legs = 0.0f;
        anim::CharacterAnimationInput::SeatExtras more;
        jeep_seat(J, hip_d, hl, hr, legs, &more);
        const glm::mat4 hip = B * glm::translate(glm::mat4(1.0f), glm::vec3(f.seat_x, J.hip.y, J.hip.z));
        const int hj = art.rig()[anim::Role::Hips];
        const glm::vec3 rest = hj >= 0 ? art.skeleton().rest_pos[size_t(hj)] : glm::vec3(0.0f, 0.95f, 0.0f);
        model = net::player_body_frame(hip) * glm::translate(glm::mat4(1.0f), -rest);      // (a player's smaller body, its hips on the seat)
        const glm::mat4 inv = glm::inverse(model);
        in.take_seat(more, inv);
        in.seat_hand_l = glm::vec3(inv * glm::vec4(hl, 1.0f));
        in.seat_hand_r = glm::vec3(inv * glm::vec4(hr, 1.0f));
        in.seat_legs = legs;
        in.seated = true;
        in.position = glm::vec3(model[3]);
        in.velocity = J.st.velocity;
        in.facing_yaw = car_yaw(B);
        r.has_last = false;
    } else {
        const float wy = car_yaw(B) + f.yaw;
        const glm::vec3 fwd(std::sin(wy), 0.0f, -std::cos(wy)), right(std::cos(wy), 0.0f, std::sin(wy));
        const glm::vec3 feet(B * glm::vec4(f.feet, 1.0f));
        model = net::player_body_frame(glm::mat4(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(feet, 1.0f)));
        const float dt = std::max(in.dt, 1e-3f);
        const glm::vec3 v = r.has_last ? (feet - r.last_feet) / dt : glm::vec3(0.0f);
        r.last_feet = feet; r.has_last = true;
        in.position = feet;
        in.velocity = v;
        in.desired_velocity = glm::vec3(v.x, 0.0f, v.z);
        in.facing_yaw = wy;
        if (f.clip) {
            const anim::ClipId clip = entry_clip(art, int(P.g.variant), f.clip == 1);
            if (clip >= 0) {
                const glm::mat4 inv = glm::inverse(model);
                in.action_clip = clip;
                in.action_time = glm::clamp(f.clip_k, 0.0f, 1.0f) * art.clip(clip).duration;
                in.action_warp = true;
                in.action_hips = glm::vec3(inv * B * glm::vec4(P.g.hip, 1.0f));
                in.action_warp_from_start = f.clip == 2;
                in.action_end_at_origin = f.clip == 2;
                in.action_mirror = f.mirror;
                in.velocity = in.desired_velocity = glm::vec3(0.0f);
            }
        }
    }
    // the hands on what they hold (the hold layer: last, over whatever is below)
    const glm::mat4 inv = glm::inverse(model);
    in.hold_hands = 0;
    for (int h = 0; h < 2; ++h) {
        if (!f.hold[h]) continue;
        in.hold_hands |= uint8_t(1u << h);
        const glm::vec3 g = glm::vec3(inv * B * glm::vec4(f.grip[h], 1.0f));
        const glm::vec3 shoulder(h == 0 ? -0.18f : 0.18f, 1.40f, 0.0f);
        glm::vec3 fingers = g - shoulder;
        fingers = glm::length(fingers) > 1e-3f ? glm::normalize(fingers) : glm::vec3(0.0f, 0.0f, -1.0f);
        glm::vec3 palm = glm::cross(fingers, glm::vec3(0.0f, 1.0f, 0.0f));
        palm = glm::length(palm) > 1e-3f ? glm::normalize(palm) : glm::vec3(1.0f, 0.0f, 0.0f);
        in.hold_grip[h] = g;
        in.hold_fingers[h] = fingers;
        in.hold_palm[h] = h == 0 ? palm : -palm;
        in.hold_curl[h] = 0.85f;
    }
    in.hold_halflife = 0.10f;
    in.has_look_at = true;
    in.look_at = glm::vec3(inv * B * glm::vec4(f.look, 1.0f));
    in.look_weight = 4.0f;
    in.teleported = false;
    return true;
}

void VulkanEngine::car_entry_after_pose(const anim::CharacterAnimator& a, const glm::mat4& model) {
    if (!centry_ || !centry_->local.active || !anim_set_.ok()) return;
    const int hj = anim_set_.runtime->rig()[anim::Role::Head];
    const auto m = a.model();
    if (hj < 0 || size_t(hj) >= m.size()) return;
    centry_->head = glm::vec3(model * m[size_t(hj)][3]);
    centry_->head_ok = std::isfinite(centry_->head.x + centry_->head.y + centry_->head.z);
}

}  // namespace vibe

namespace vibe {
void VulkanEngine::car_entry_cancel() {
    if (!centry_ || !centry_->local.active) return;
    if (centry_->local.car) centry_->local.car->door_drive[0] = centry_->local.car->door_drive[1] = -1.0f;
    centry_->local = CarEntryState::Run{};
}
}  // namespace vibe

// ---------------------------------------------------------------------------------------------
// A PASSENGER WHO SHOOTS (2026-11-27). Beside another player's driver (jeep_ride_) the gun stays in
// hand. From the seat it fires through the window in a narrow arc to that side (25 .. 155 degrees from
// straight ahead; an open side - the jeep - 0 .. 180). Aiming (the right button) the body leans out of
// the window: it rolls out about the car's length and the hips slide toward the door by the kind's
// lean_deg / lean_out (npc/car_handling.h kCarEntry), the eye goes out with the head (the car's own
// pitch and roll carry through), and the arc opens to everything on that side from 15 degrees across
// the bonnet to 20 past straight back, 50 down to 60 up. A reload pulls the body back in. Leaned out,
// the head striking a wall, a post or another car hurts (20) and the body is pulled back in for a
// second. The lean goes to the others in PackedState::lean (protocol 16); their machines pose the
// body leaned out the same way, the weapon in the hands and the place a shot finds it with it.
// Hooks: VIBE_TEST_RIDE_LEAN=1 (leaned out without the button), VIBE_TEST_RIDE_CAM=1 (the head drawn).
namespace vibe {

glm::mat4 VulkanEngine::ride_hip(int car, float lean) const {
    if (car < 0 || size_t(car) >= jeep_all_.size()) return glm::mat4(1.0f);
    const JeepState& J = *jeep_all_[size_t(car)];
    const float s = J.hip.x < 0.0f ? 1.0f : -1.0f;               // (the passenger's side: the other one)
    const glm::vec3 seat(-J.hip.x, J.hip.y, J.hip.z);
    const float k = glm::smoothstep(0.0f, 1.0f, lean);
    return J.st.body * glm::translate(glm::mat4(1.0f), seat + glm::vec3(s * J.lean_out * k, 0.08f * k, 0.0f)) *
           glm::rotate(glm::mat4(1.0f), -s * J.lean_rad * k, glm::vec3(0.0f, 0.0f, 1.0f));
}

bool VulkanEngine::ride_seat_pose(int car, float lean, float yaw, float pitch, glm::mat4& hip, glm::vec3& hand_l, glm::vec3& hand_r, float& legs,
                                  anim::CharacterAnimationInput::SeatExtras* more) const {
    if (!jeep_passenger_seat(car, hip, hand_l, hand_r, legs, more)) return false;
    if (lean <= 0.01f) return true;
    hip = ride_hip(car, lean);
    // the hands on the gun, along the aim, in front of the leaned-out shoulders
    const glm::vec3 eye(hip * glm::vec4(0.0f, 0.70f, 0.0f, 1.0f));
    const glm::vec3 f(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
    glm::vec3 r = glm::cross(f, glm::vec3(0.0f, 1.0f, 0.0f));
    r = glm::length(r) > 1e-3f ? glm::normalize(r) : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 u = glm::cross(r, f);
    const float k = glm::smoothstep(0.2f, 0.9f, lean);
    hand_r = glm::mix(hand_r, eye + f * 0.22f + r * 0.08f - u * 0.20f, k);
    hand_l = glm::mix(hand_l, eye + f * 0.52f - r * 0.02f - u * 0.16f, k);
    return true;
}

// THE LEAN'S CLIPS (2026-11-28, made by the motion generator): the upper body from car_lean_out by how far out
// the body is (the trunk bends out, the rifle comes up), from car_lean_in on the way back; over the seat pose and
// the procedural roll of ride_hip, under the hands, which stay on the gun (the seat's hand fitting is last). The
// clips lean to the right: a passenger on the left plays them mirrored.
void VulkanEngine::ride_lean_layer(int car, float lean, bool rising, anim::CharacterAnimationInput& in) const {
    // (the passenger's side window is wound down as the lean begins - before the head is at it - and stays down)
    if (car >= 0 && size_t(car) < jeep_all_.size() && lean > 0.0f) {
        JeepState& J = *jeep_all_[size_t(car)];
        float& wd = J.win_down[J.hip.x < 0.0f ? 1 : 0];
        wd = std::max(wd, std::min(1.0f, lean * 3.0f));
    }
    if (lean <= 0.02f || !anim_set_.ok() || car < 0 || size_t(car) >= jeep_all_.size() || std::getenv("VIBE_NO_LEAN_CLIP")) return;
    const anim::IAnimationRuntime& art = *anim_set_.runtime;
    anim::ClipId c = art.find_clip(rising ? "car_lean_out" : "car_lean_in");
    if (c < 0) c = art.find_clip("car_lean_out");
    if (c < 0) return;
    const float dur = art.clip(c).duration;
    const float k = glm::smoothstep(0.0f, 1.0f, lean);
    in.layer_clip = c;
    in.layer_mask = anim::LayerMask::UpperBody;
    in.layer_time = (rising ? k : 1.0f - k) * dur;
    in.layer_weight = 0.85f * glm::smoothstep(0.02f, 0.25f, lean);
    in.life_on_clip = true;                                   // (the seat pose takes the clip layer only for somebody who "stays")
    in.action_mirror = jeep_all_[size_t(car)]->hip.x > 0.0f;  // (the driver on the right: the passenger leans out to the left)
}

void VulkanEngine::ride_tick(InputFrame& in, float dt) {
    if (jeep_ride_ < 0 || size_t(jeep_ride_) >= jeep_all_.size()) { ride_lean_ = 0.0f; return; }
    const JeepState& J = *jeep_all_[size_t(jeep_ride_)];
    static const bool kLean = std::getenv("VIBE_TEST_RIDE_LEAN") != nullptr;
    ride_bump_t_ = std::max(0.0f, ride_bump_t_ - dt);
    const bool want = (body_aim_ || kLean) && body_reload_left_ <= 0.0f && ride_bump_t_ <= 0.0f;
    ride_lean_ = glm::clamp(ride_lean_ + glm::clamp((want ? 1.0f : 0.0f) - ride_lean_, -dt / 0.30f, dt / 0.35f), 0.0f, 1.0f);
    // the arc: the aim in the car's frame, + toward the passenger's side
    const float s = J.hip.x < 0.0f ? 1.0f : -1.0f;
    const glm::vec3 d = glm::transpose(glm::mat3(J.st.body)) * player_.forward();
    const float rel = glm::degrees(std::atan2(d.x, -d.z)) * s, pit = glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)));
    const bool open = J.entry_variant == 0;
    bool ok;
    if (ride_lean_ > 0.6f) ok = (rel > -15.0f || rel < -160.0f) && pit > -50.0f && pit < 60.0f;
    else ok = rel > (open ? 0.0f : 25.0f) && rel < (open ? 180.0f : 155.0f) && pit > -30.0f && pit < 25.0f;
    if (!ok) { in.fire = false; in.fire_held = false; }
}

void VulkanEngine::ride_check_bump() {
    if (jeep_ride_ < 0 || ride_lean_ < 0.5f || size_t(jeep_ride_) >= jeep_all_.size()) return;
    const JeepState& J = *jeep_all_[size_t(jeep_ride_)];
    const glm::vec3 head(ride_hip(jeep_ride_, ride_lean_) * glm::vec4(0.0f, 0.74f, 0.0f, 1.0f));
    bool hit = false;
    for (const std::vector<collision::AABB>* set : { static_cast<const std::vector<collision::AABB>*>(&world_.aabbs), &pkg_colliders() }) for (const auto& a : *set)
        if (head.x > a.min.x - 0.1f && head.x < a.max.x + 0.1f && head.y > a.min.y - 0.1f && head.y < a.max.y + 0.1f && head.z > a.min.z - 0.1f && head.z < a.max.z + 0.1f) { hit = true; break; }
    for (const JeepState* c : jeep_all_) {
        if (hit || c == &J || !c->posed) continue;
        const glm::vec3 l = to_car(c->st.body, head);
        for (const auto& b : c->boxes) if (glm::all(glm::lessThan(glm::abs(l - b.center), b.half_extents + glm::vec3(0.1f)))) { hit = true; break; }
    }
    if (!hit) return;
    ride_lean_ = 0.0f; ride_bump_t_ = 1.0f;
    if (mp_) { mp_->health = std::max(1.0f, mp_->health - 20.0f); mp_->hurt = 1.0f; }
    ++body_hit_seq_;
    log::infof("[ride] leaning out of %s, the head struck something", J.dir.c_str());
}

}  // namespace vibe

namespace vibe {
// (VIBE_TEST_RIDE_AIM=<deg from ahead toward the passenger's side>,<deg up>: the aim held there;
//  VIBE_TEST_RIDE_CAM=<x>,<y>,<z>: the view from there in the car's frame, at the passenger's head)
void VulkanEngine::ride_test_view() {
    ride_aim_yaw_ = player_.yaw; ride_aim_pitch_ = player_.pitch;
    if (jeep_ride_ < 0 || size_t(jeep_ride_) >= jeep_all_.size()) return;
    const JeepState& J = *jeep_all_[size_t(jeep_ride_)];
    const glm::mat4& B = J.st.body;
    if (const char* ta = std::getenv("VIBE_TEST_RIDE_AIM")) {
        float yr = 90.0f, pr = 0.0f; std::sscanf(ta, "%f,%f", &yr, &pr);
        const float s = J.hip.x < 0.0f ? 1.0f : -1.0f;
        ride_aim_yaw_ = car_yaw(B) + s * glm::radians(yr); ride_aim_pitch_ = glm::radians(pr);
        player_.yaw = ride_aim_yaw_; player_.pitch = ride_aim_pitch_;
    }
    if (const char* tc = std::getenv("VIBE_TEST_RIDE_CAM")) {
        glm::vec3 o(3.5f, 1.8f, -2.5f); std::sscanf(tc, "%f,%f,%f", &o.x, &o.y, &o.z);
        const glm::vec3 eye(B * glm::vec4(o, 1.0f));
        const glm::vec3 at(ride_hip(jeep_ride_, ride_lean_) * glm::vec4(0.0f, 0.5f, 0.0f, 1.0f));
        const glm::vec3 d = glm::normalize(at - eye);
        player_.yaw = std::atan2(d.x, -d.z); player_.pitch = std::asin(glm::clamp(d.y, -1.0f, 1.0f));
        player_.position = eye - (player_.eye_position() - player_.position);
        prev_player_position_ = player_.position;
    }
}
}  // namespace vibe
