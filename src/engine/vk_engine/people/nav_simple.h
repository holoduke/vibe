#pragma once
// THE SIMPLE NAV QUERY (2026-12-10): npc/nav_query.h answered with what the game has today - the physics' static colliders
// and the NPC world's cars - until a navmesh (static tiles, moving obstacles, its own thread) takes its place behind the
// same interface. The fight (npc/combat_ai.h, people/wanted_world.cpp) is the only user.
//
//   PATHS     asked now, answered at the next tick() (shaped as the navmesh's async queries will be): the straight line
//             when it is walkable, else one detour point to either side of its middle (4, 8, 12 m out) that makes both
//             halves walkable, else the straight line anyway (the mover stops where it is barred: npc::World::fight).
//   WALKABLE  a clear line at the knee and at the chest, and no rise of more than a step between samples 1.5 m apart.
//   COVER     24 rays at 0.8 m round the place, out to the radius: a point 0.7 m short of each thing they meet, facing
//             it (high when a ray at 1.7 m from there meets it too); and the four sides of every car standing near.
#include <glm/glm.hpp>

#include "engine/physics_world.h"
#include "npc/nav_query.h"
#include "npc/npc.h"

#include <cmath>
#include <functional>
#include <vector>

namespace vibe {

class NavSimple final : public npc::NavQuery {
public:
    const PhysicsWorld* phys = nullptr;
    const std::vector<npc::View>* views = nullptr;
    std::function<float(float, float)> ground;          // the land's height (null: the points' own)

    // Once a frame: the requests asked before it are answered from now on.
    void tick() {
        for (Req& r : reqs_) r.ready = true;
        if (reqs_.size() > 256) reqs_.erase(reqs_.begin(), reqs_.begin() + long(reqs_.size() - 256));      // (never picked up)
    }

    uint32_t request_path(glm::vec3 from, glm::vec3 to, float) override {
        const uint32_t id = next_++;
        if (next_ == 0) next_ = 1;      // (never 0)
        reqs_.push_back({ id, from, to, false });
        return id;
    }
    bool path_ready(uint32_t id, std::vector<glm::vec3>& out) override {
        for (size_t i = 0; i < reqs_.size(); ++i) {
            if (reqs_[i].id != id) continue;
            if (!reqs_[i].ready) return false;
            out = plan(reqs_[i].a, reqs_[i].b);
            reqs_.erase(reqs_.begin() + long(i));
            return true;
        }
        return false;
    }
    bool line_clear(glm::vec3 a, glm::vec3 b) override {
        if (!phys) return true;
        const glm::vec3 d = b - a;
        const float l = glm::length(d);
        return l < 0.05f || !phys->raycast_static(a, d / l, l).hit;
    }
    bool raycast_walkable(glm::vec3 a, glm::vec3 b) override {
        const glm::vec3 knee(0.0f, 0.5f, 0.0f), chest(0.0f, 1.2f, 0.0f);
        if (!line_clear(a + knee, b + knee) || !line_clear(a + chest, b + chest)) return false;
        if (!ground) return true;
        const float l = glm::length(glm::vec2(b.x - a.x, b.z - a.z));
        const int n = std::max(1, int(l / 1.5f));
        float y = ground(a.x, a.z);
        for (int k = 1; k <= n; ++k) {
            const glm::vec3 p = a + (b - a) * (float(k) / float(n));
            const float g = ground(p.x, p.z);
            if (std::abs(g - y) > 1.0f) return false;
            y = g;
        }
        return true;
    }
    void cover_candidates(glm::vec3 c, float radius, std::vector<npc::CoverPoint>& out) override {
        if (phys) {
            const glm::vec3 o = c + glm::vec3(0.0f, 0.8f, 0.0f);
            for (int k = 0; k < 24; ++k) {
                const float a = float(k) * (6.2831853f / 24.0f);
                const glm::vec3 d(std::sin(a), 0.0f, -std::cos(a));
                const auto h = phys->raycast_static(o, d, radius);
                if (!h.hit || h.distance < 1.0f) continue;
                if (std::abs(h.normal.y) > 0.7f) continue;                 // (the ground rising: not a thing to hide behind)
                npc::CoverPoint p;
                p.pos = h.position - d * 0.7f;
                p.pos.y = ground ? ground(p.pos.x, p.pos.z) : c.y;
                if (std::abs(p.pos.y - c.y) > 3.0f) continue;
                p.normal = d;
                p.low = !phys->raycast_static(p.pos + glm::vec3(0.0f, 1.7f, 0.0f), d, 1.4f).hit;
                out.push_back(p);
            }
        }
        if (views)
            for (const npc::View& v : *views) {
                if (v.kind != npc::Kind::Car || v.hidden || std::abs(v.speed) > 0.5f) continue;
                if (glm::length(glm::vec2(v.pos.x - c.x, v.pos.z - c.z)) > radius) continue;
                const glm::vec3 f(std::sin(v.yaw), 0.0f, -std::cos(v.yaw)), r(std::cos(v.yaw), 0.0f, std::sin(v.yaw));
                const glm::vec3 axis[4] = { f, -f, r, -r };
                const float half[4] = { 2.35f, 2.35f, 1.0f, 1.0f };
                for (int k = 0; k < 4; ++k) {
                    npc::CoverPoint p;
                    p.pos = v.pos + axis[k] * (half[k] + 0.7f);
                    p.pos.y = ground ? ground(p.pos.x, p.pos.z) : v.pos.y;
                    p.normal = -axis[k];
                    p.low = true;
                    out.push_back(p);
                }
            }
    }

private:
    struct Req { uint32_t id; glm::vec3 a, b; bool ready; };
    std::vector<Req> reqs_;
    uint32_t next_ = 1;

    std::vector<glm::vec3> plan(glm::vec3 a, glm::vec3 b) {
        if (raycast_walkable(a, b)) return { a, b };
        const glm::vec2 d(b.x - a.x, b.z - a.z);
        const float l = glm::length(d);
        if (l > 1e-3f) {
            const glm::vec3 side(-d.y / l, 0.0f, d.x / l), mid = 0.5f * (a + b);
            for (float s : { 4.0f, -4.0f, 8.0f, -8.0f, 12.0f, -12.0f }) {
                glm::vec3 m = mid + side * s;
                if (ground) m.y = ground(m.x, m.z);
                if (raycast_walkable(a, m) && raycast_walkable(m, b)) return { a, m, b };
            }
        }
        return { a, b };
    }
};

}  // namespace vibe
