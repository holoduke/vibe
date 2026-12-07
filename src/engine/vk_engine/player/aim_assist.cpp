// AIM ASSIST ON THE CONTROLLER (2026-12-06; the rules: game/aim_assist.h, tests [aimassist]).
//
// The engine's side: who is a target this frame, the line of sight, and where the four helps act -
//   aim_assist_look_scale()   the look stick's speed (game_loop.cpp, the stick's block): FRICTION
//   aim_assist_tick()         after the stick: the SNAP when the sights go up, the PULL
//   aim_assist_bend()         a shot's direction before the weapon's spread (game_loop.cpp): BEND
// Only on foot (and as a passenger), with a gun in the hand, while the controller was the last thing
// touched (the mouse: nothing of this), and by the Controls tab's strength (off / light / normal / strong).
//
// TARGETS - only what is hostile to the player:
//   - the other players of a multiplayer session (they can shoot him)
//   - the enemy aircraft (not the airstrike he called himself; not one already shot down)
// The people of the NPC world are never targets: nobody of them is the player's enemy. When somebody
// of them becomes one, he is added in gather() with `hostile` set - nothing else changes.
// In sight: a ray through the physics world (walls, cars, rocks) and along the ground, stopping short
// of the target itself.
//
// Hooks: VIBE_TEST_AIMASSIST=walk[,<metres>] | wall | people (below); the `[pad] aim assist` lines
// with VIBE_LOG_PAD=1 or a synthetic controller (VIBE_TEST_PAD).
#include "engine/vk_engine.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/spacejets.h"

#include "engine/log.h"
#include "engine/physics_world.h"
#include "engine/terrain.h"
#include "engine/window.h"
#include "game/aim_assist.h"
#include "npc/npc.h"

#include <imgui.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace vibe {

namespace {

namespace aim = game::aim;

struct Last { uint32_t id = 0; glm::vec3 pos{0.0f}; bool seen = false; };

struct AimAssistState {
    std::vector<aim::Target> targets;
    std::vector<Last> last;             // where each target was a frame ago (its velocity)
    aim::Tracker tracker;
    aim::Snap    snap;
    aim::Pick    pick;
    aim::Target  target;                // the picked one (a copy: `targets` is rebuilt each frame)
    bool   on = false;
    bool   was_aim = false;
    float  scale = 1.0f;                // the look stick's speed this frame
    float  zoom = 1.0f;
    aim::Tuning tuning;
    // the test's own target (VIBE_TEST_AIMASSIST=walk / wall)
    bool      syn_set = false;
    glm::vec3 syn_origin{0.0f}, syn_right{1.0f, 0.0f, 0.0f};
    glm::vec3 syn_pos{0.0f};
    float     syn_t = 0.0f;
    float     log_t = 0.0f;
    int       blocked_logged = -1;
};
AimAssistState g_aa;

constexpr uint32_t kIdPlayer = 0x10000000u, kIdJet = 0x20000000u, kIdPerson = 0x30000000u, kIdSyn = 0x40000000u;

// VIBE_TEST_AIMASSIST=walk[,<metres>]: a target of the test's own walks to and fro across the view, that far ahead (18 m) of where the player stands at frame 30 - drawn as a frame on the screen; `wall`: it stands 4 m BEHIND the first solid thing ahead (never to be chosen); `people`: the NPC world's people count as hostile.
const char* test_mode() { static const char* e = std::getenv("VIBE_TEST_AIMASSIST"); return e; }
bool logging() {
    static const bool on = std::getenv("VIBE_LOG_PAD") != nullptr || std::getenv("VIBE_TEST_PAD") != nullptr || test_mode() != nullptr;
    return on;
}
const char* kind_name(aim::Kind k) { return k == aim::Kind::Person ? "person" : k == aim::Kind::Vehicle ? "vehicle" : "aircraft"; }

}  // namespace

// Is the target in sight from the eye? (`blocked_at`: how far along the line it is not.)
bool VulkanEngine::aim_assist_sight(glm::vec3 eye, glm::vec3 at, float radius, float* blocked_at) const {
    const glm::vec3 d = at - eye;
    const float len = glm::length(d);
    const float reach = len - radius - 0.4f;
    if (reach <= 0.6f) return true;
    const glm::vec3 dir = d / len;
    if (physics_) {
        const PhysicsWorld::RayHit h = physics_->raycast(eye + dir * 0.5f, dir, reach - 0.5f);
        if (h.hit) { if (blocked_at) *blocked_at = h.distance + 0.5f; return false; }
    }
    // the ground (the physics has it only near the player): a hill between the two
    float s = 1.0f, step = 1.5f;
    const float far_s = std::min(reach, 900.0f);
    while (s < far_s) {
        const glm::vec3 p = eye + dir * s;
        const float g = (std::abs(p.x) < 1022.0f && std::abs(p.z) < 1022.0f) ? sample_terrain_height(p.x, p.z)
                                                                              : world_ground_height(p.x, p.z, rt_.water_level, 6);
        if (p.y < g - 0.15f) { if (blocked_at) *blocked_at = s; return false; }
        s += step;
        step = std::min(step * 1.1f, 10.0f);
    }
    return true;
}

// FRICTION: what the look stick's turn is multiplied by this frame (worked out by the last tick).
float VulkanEngine::aim_assist_look_scale() const { return g_aa.on ? g_aa.scale : 1.0f; }

void VulkanEngine::aim_assist_tick(const InputFrame& in, float dt) {
    AimAssistState& S = g_aa;
    const int strength = std::clamp(input_.pad_aim_assist, 0, 3);
    const bool rifle = weapon_ == 2;
    S.on = state_ == State::Playing && in_using_pad_ && strength > 0 && game_.weapons_enabled && gun_in_hand() && !terrain_edit_mode_ &&
           !fly_mode_ && !jeep_driving() && !pilot_flying() && !sleep_busy();
    S.scale = 1.0f;
    const char* test = test_mode();
    // the test's own target: where it is now (it walks whether or not the assist is on)
    if (test && state_ == State::Playing && (!std::strncmp(test, "walk", 4) || !std::strncmp(test, "wall", 4))) {
        if (!S.syn_set && frame_number_ >= 30) {
            const glm::vec3 eye = player_.eye_position();
            const glm::vec3 fw(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw));
            S.syn_right = glm::vec3(-fw.z, 0.0f, fw.x);
            float ahead = 18.0f;
            if (test[2] == 'l' && test[3] == 'k') { if (const char* c = std::strchr(test, ',')) ahead = std::max(3.0f, float(std::atof(c + 1))); }
            else {
                // behind the first solid thing along the view
                float hit = 60.0f;
                if (float b = 0.0f; !aim_assist_sight(eye, eye + player_.forward() * 60.0f, 0.0f, &b)) hit = b;
                ahead = hit + 4.0f;
                S.syn_right = glm::vec3(0.0f);
                log::infof("[pad] aim assist test: the target stands %.1f m ahead, 4 m behind what is solid at %.1f m", double(ahead), double(hit));
            }
            S.syn_origin = eye + (test[2] == 'l' && test[3] == 'k' ? fw : player_.forward()) * ahead - glm::vec3(0.0f, 0.25f, 0.0f);
            S.syn_set = true; S.syn_t = 0.0f;
        }
        if (S.syn_set) {
            S.syn_t += dt;
            // 1.4 m/s, 5 m each way: a triangle wave
            const float period = 20.0f / 1.4f;
            const float u = std::fmod(S.syn_t / period + 0.25f, 1.0f);
            const float x = (u < 0.5f ? u * 4.0f - 1.0f : 3.0f - u * 4.0f) * 5.0f;
            S.syn_pos = S.syn_origin + S.syn_right * x;
        }
    }
    if (!S.on) {
        S.tracker.reset(); S.snap.stop(); S.pick = aim::Pick{}; S.was_aim = body_aim_;
        return;
    }
    S.tuning = aim::tuning(strength, rifle ? aim::Weapon::Rifle : aim::Weapon::Laser);
    const aim::Tuning& T = S.tuning;
    S.zoom = glm::clamp(std::tan(glm::radians(view_fov_deg_) * 0.5f) / std::tan(glm::radians(rt_.fov_vertical_deg()) * 0.5f), 0.1f, 1.0f);
    const glm::vec3 eye = player_.eye_position();

    // ---- who is a target ----
    S.targets.clear();
    if (net_ && mp_) {
        for (const MpAvatar& a : mp_->avatars) {
            if (a.id == 0 || !a.present || a.die || a.dying_t >= 0.0f) continue;
            aim::Target t;
            t.id = kIdPlayer | a.id; t.kind = aim::Kind::Person; t.hostile = true;
            t.pos = a.eye - glm::vec3(0.0f, 0.30f, 0.0f); t.radius = 0.35f;
            S.targets.push_back(t);
        }
    }
    if (spacejet_ && game_.aircraft_enabled) {
        for (const SpacejetFlight& f : spacejet_->flights) {
            if (f.strike || f.dead || f.destroying) continue;
            aim::Target t;
            t.id = kIdJet | (f.id & 0x0FFFFFFFu); t.kind = aim::Kind::Aircraft; t.hostile = true;
            t.pos = f.pos; t.vel = f.fwd * f.speed; t.radius = 6.0f * std::max(f.scale, 0.5f);
            S.targets.push_back(t);
        }
    }
    if (test && !std::strcmp(test, "people")) {
        for (const npc::View& v : npc_views_) {
            if (v.kind != npc::Kind::Person || v.hidden) continue;
            aim::Target t;
            t.id = kIdPerson | v.id; t.kind = aim::Kind::Person; t.hostile = true;
            t.pos = v.pos + glm::vec3(0.0f, 1.25f, 0.0f); t.radius = 0.35f;
            S.targets.push_back(t);
        }
    }
    if (S.syn_set) {
        aim::Target t;
        t.id = kIdSyn; t.kind = aim::Kind::Person; t.hostile = true; t.pos = S.syn_pos; t.radius = 0.35f;
        S.targets.push_back(t);
    }
    // their velocities, where nobody told us: from where they were a frame ago
    for (Last& l : S.last) l.seen = false;
    for (aim::Target& t : S.targets) {
        Last* l = nullptr;
        for (Last& x : S.last) if (x.id == t.id) { l = &x; break; }
        if (!l) { S.last.push_back(Last{ t.id, t.pos, true }); continue; }
        if (t.kind != aim::Kind::Aircraft && dt > 1e-4f) {
            const glm::vec3 v = (t.pos - l->pos) / dt;
            if (glm::dot(v, v) < 40.0f * 40.0f) t.vel = v;          // (a respawn is not a speed)
        }
        l->pos = t.pos; l->seen = true;
    }
    std::erase_if(S.last, [](const Last& l) { return !l.seen; });

    const auto visible = [&](const aim::Target& t) { return aim_assist_sight(eye, t.pos, t.radius); };
    const int n = int(S.targets.size());

    // ---- SNAP: the sights went up ----
    if (body_aim_ && !S.was_aim && n > 0) {
        const aim::Pick p = aim::pick(eye, player_.yaw, player_.pitch, S.targets.data(), n, T, T.snap_cone, S.zoom, visible);
        S.snap.start(p, T);
        if (logging()) {
            if (p) log::infof("[pad] aim assist: sights up - snap toward a %s at %.1f m, %.2f deg off (turning %.2f deg over %.2f s)", kind_name(S.targets[size_t(p.index)].kind),
                              double(p.dist), double(glm::degrees(p.ang)), double(glm::degrees(std::hypot(S.snap.yaw, S.snap.pitch))), double(T.snap_time));
            else log::infof("[pad] aim assist: sights up - nobody in the snap cone (%.0f deg)%s", double(glm::degrees(T.snap_cone)), p.blocked ? ", somebody there is not in sight" : "");
        }
    }
    if (!body_aim_) S.snap.stop();
    S.was_aim = body_aim_;
    {
        const glm::vec2 d = S.snap.step(dt);
        player_.yaw += d.x; player_.pitch += d.y;
    }

    // ---- the target under or near the reticle: FRICTION for the next turn of the stick, PULL now ----
    aim::Pick p;
    if (n > 0) p = aim::pick(eye, player_.yaw, player_.pitch, S.targets.data(), n, T, std::max(T.friction_margin, T.pull_margin), S.zoom, visible);
    S.pick = p;
    glm::vec2 pulled(0.0f);
    if (p) {
        S.target = S.targets[size_t(p.index)];
        S.scale = aim::friction(p, T, S.zoom);
        const bool active = in.move_x != 0.0f || in.move_y != 0.0f || in.look_x != 0.0f || in.look_y != 0.0f || in.fwd || in.back || in.left || in.right;
        pulled = S.tracker.pull(p, &S.target, eye, T, S.zoom, active, dt);
        player_.yaw += pulled.x; player_.pitch += pulled.y;
    } else {
        S.tracker.reset();
    }
    constexpr float kPitchCap = 1.5607963f;
    player_.pitch = glm::clamp(player_.pitch, -kPitchCap, kPitchCap);

    if (logging()) {
        S.log_t -= dt;
        if (p && S.log_t <= 0.0f) {
            S.log_t = 0.25f;
            log::infof("[pad] aim assist: %s at %.1f m, reticle %.2f deg off its middle (its size %.2f deg), stick x %.2f, pull %+.3f / %+.3f deg%s%s", kind_name(S.target.kind), double(p.dist),
                       double(glm::degrees(p.ang)), double(glm::degrees(p.ang_radius)), double(S.scale), double(glm::degrees(pulled.x)), double(glm::degrees(pulled.y)),
                       S.snap.busy() ? ", snapping" : "", p.blocked ? " (a nearer one is not in sight)" : "");
            S.blocked_logged = -1;
        } else if (!p && p.blocked > 0 && S.blocked_logged != p.blocked) {
            S.blocked_logged = p.blocked;
            float at = 0.0f;
            // (which one: the nearest to the reticle of those in the cone)
            const aim::Pick q = aim::pick(eye, player_.yaw, player_.pitch, S.targets.data(), n, T, std::max(T.friction_margin, T.pull_margin), S.zoom, [](const aim::Target&) { return true; });
            if (q) aim_assist_sight(eye, S.targets[size_t(q.index)].pos, S.targets[size_t(q.index)].radius, &at);
            log::infof("[pad] aim assist: %d in the cone, none in sight (a %s at %.1f m, %.2f deg off: the line to it is blocked at %.1f m) - no help", p.blocked,
                       q ? kind_name(S.targets[size_t(q.index)].kind) : "target", double(q.dist), double(glm::degrees(q.ang)), double(at));
        } else if (!p && p.blocked == 0) {
            S.blocked_logged = -1;
        }
    }
}

// BEND: the direction the next shot leaves in, before the weapon's spread.
glm::vec3 VulkanEngine::aim_assist_bend(glm::vec3 origin, glm::vec3 dir, bool rifle) {
    const AimAssistState& S = g_aa;
    if (!S.on || !S.pick) return dir;
    const float speed = std::max(10.0f, game_.bullet_speed) * (rifle ? kRifleSpeedScale : 1.0f);
    const glm::vec3 out = aim::bend(dir, origin, S.target, S.tuning, S.zoom, speed);
    if (logging() && glm::dot(out, dir) < 0.9999999f)
        log::infof("[pad] aim assist: shot bent %.2f deg onto the %s at %.1f m", double(glm::degrees(std::acos(std::min(1.0f, glm::dot(out, dir))))), kind_name(S.target.kind), double(S.pick.dist));
    return out;
}

// The test's own target, as a frame on the screen (VIBE_TEST_AIMASSIST=walk / wall): amber while it
// is the assist's target, grey otherwise.
void VulkanEngine::aim_assist_hud() {
    const AimAssistState& S = g_aa;
    if (!S.syn_set || !imgui_initialized_ || state_ != State::Playing) return;
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    auto proj = [&](glm::vec3 w, ImVec2& out) {
        const glm::vec4 cl = current_frame_view_.vp * glm::vec4(w, 1.0f);
        if (cl.w < 0.2f) return false;
        out = ImVec2((cl.x / cl.w * 0.5f + 0.5f) * disp.x, (cl.y / cl.w * 0.5f + 0.5f) * disp.y);
        return true;
    };
    ImVec2 top, bot;
    if (!proj(S.syn_pos + glm::vec3(0.0f, 0.45f, 0.0f), top) || !proj(S.syn_pos - glm::vec3(0.0f, 1.25f, 0.0f), bot)) return;
    const float h = std::abs(bot.y - top.y), w = h * 0.36f;
    const float y0 = std::min(top.y, bot.y), cx = 0.5f * (top.x + bot.x);
    const bool mine = S.on && S.pick && S.target.id == kIdSyn;
    const ImU32 col = mine ? IM_COL32(255, 255, 255, 255) : IM_COL32(200, 205, 212, 200);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRect(ImVec2(cx - w * 0.5f, y0), ImVec2(cx + w * 0.5f, y0 + h), col, 0.0f, 0, 2.0f);
    dl->AddCircleFilled(ImVec2(cx, y0 + h * 0.26f), 3.0f, col);
    dl->AddText(ImVec2(cx + w * 0.5f + 6.0f, y0), col, mine ? "TEST TARGET (assisted)" : "TEST TARGET");
}

}  // namespace vibe
