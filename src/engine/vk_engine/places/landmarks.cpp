// FAR LANDMARKS (2026-11-30): things that stand tall enough to be seen from far further off than
// anything is streamed in - a tower on the horizon ten kilometres away.
//
// What made that impossible was never the drawing distance (the far plane is 30 km): the depth
// buffer could not sort anything beyond a few kilometres (120 m steps at 10 km: reversed depth,
// shaders/depth_conv.glsl, cured that), and nothing far existed to draw - buildings belong to the
// home level or to a site, and a site is only loaded when the player is within 4.6 km of it.
//
// A landmark is neither: a handful of mesh parts that are ALWAYS there while the player is on
// the ground of home's part of the world, given their place each frame from home coordinates
// (globe::ring_now().to_chart: the engine's coordinates are re-centred as the player travels).
// They go through the same drawing as every other mesh part (castle_mesh.cpp mesh_parts_now):
// the levels made beforehand (engine/mesh_lod.h) take them down to a few hundred triangles, a
// part under a pixel and a half is not drawn at all - a lit window or a beacon still is - and
// the distance haze takes them as it takes a mountain (compose.frag: the same capped haze - by
// its real distance a tower 10 km off was gone at the haze the player has set). What reads as
// "sky" in the shaders begins at the far end now, not 4.3 km out (0.9999999, it was 0.99999).
//
// THE FIRST ONE, a test: a tower 300 m high, 10 km from the launch pad, on the nearest land in
// that ring. Its windows are lit at night; red beacons on its top. No collision, no interior,
// not in the ray tracing: it is a shape on the horizon. A real building would be a site (its
// own chart, streamed when near) with its far shape registered here.
// VIBE_NO_LANDMARKS=1: none. VIBE_LANDMARK_AT=<x>,<z>: where (home coordinates). The log tells
// where it stands.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/terrain.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace vibe {

namespace {

// A box lo .. hi: 24 vertices, flat faces.
void add_box(game::LevelMesh& m, glm::vec3 lo, glm::vec3 hi) {
    static const glm::vec3 kN[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (int f = 0; f < 6; ++f) {
        const glm::vec3 n = kN[f];
        const glm::vec3 u = std::abs(n.y) > 0.5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        const glm::vec3 v = glm::cross(n, u);
        const glm::vec3 c = 0.5f * (lo + hi), h = 0.5f * (hi - lo);
        const uint32_t base = uint32_t(m.verts.size());
        for (int k = 0; k < 4; ++k) {
            const float su = (k == 1 || k == 2) ? 1.0f : -1.0f, sv = (k >= 2) ? 1.0f : -1.0f;
            const glm::vec3 p = c + h * (n + u * su + v * sv);
            m.verts.push_back({ p, n, 0.5f + 0.5f * su, 0.5f + 0.5f * sv });
            m.bmin = glm::min(m.bmin, p); m.bmax = glm::max(m.bmax, p);
        }
        const uint32_t q[6] = { 0, 1, 2, 0, 2, 3 };
        for (uint32_t i : q) m.idx.push_back(base + i);
    }
}

}  // namespace

void VulkanEngine::init_landmarks() {
    landmark_parts_.clear(); landmark_box_.clear();
    if (std::getenv("VIBE_NO_LANDMARKS")) return;
    // (2026-11-30, later: the real tower stands 3.3 km south of the pad - rocket.cpp, assets/tower - and is a
    //  part of the level: the test tower is made only when asked for, VIBE_LANDMARK_TEST=1)
    if (!std::getenv("VIBE_LANDMARK_TEST") && !std::getenv("VIBE_LANDMARK_AT")) return;
    // Where: given, or 10 km from the launch pad on the first land found round that ring.
    float hx = 0.0f, hz = 0.0f, ground = 0.0f;
    bool found = false;
    if (const char* at = std::getenv("VIBE_LANDMARK_AT"); at && std::sscanf(at, "%f,%f", &hx, &hz) == 2) {
        ground = world_ground_height(hx, hz, rt_.water_level, 9); found = true;
    }
    for (int k = 0; k < 32 && !found; ++k) {
        const float a = float(k) * 0.19634954f;       // (from east, round by the south)
        const float x = kLaunchSiteX + std::cos(a) * 10000.0f, z = kLaunchSiteZ + std::sin(a) * 10000.0f;
        float lo = 1e9f, hi = -1e9f;
        for (int j = 0; j < 5; ++j) {
            const float h = world_ground_height(x + (j == 1 ? 40.0f : j == 2 ? -40.0f : 0.0f), z + (j == 3 ? 40.0f : j == 4 ? -40.0f : 0.0f), rt_.water_level, 9);
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
        if (lo > rt_.water_level + 4.0f && hi - lo < 25.0f) { hx = x; hz = z; ground = lo; found = true; }
    }
    if (!found) { log::info("[landmark] no land 10 km from the launch pad: no tower"); return; }
    landmark_home_ = glm::vec3(hx, ground, hz);

    // The tower, in home coordinates: a shaft, two set-backs, a mast; its floors' window bands;
    // beacons. Dark glass and concrete by day, the bands lit at night.
    const glm::vec3 o(hx, ground - 6.0f, hz);       // (its foot a little in the ground: the land is not level)
    game::LevelMesh body;
    body.tint = glm::vec3(1.0f); body.fallback = glm::vec3(0.10f, 0.12f, 0.15f);       // (dark glass: a silhouette against the sky from far off) body.relief = 0.0f;
    add_box(body, o + glm::vec3(-22.0f, 0.0f, -22.0f), o + glm::vec3(22.0f, 226.0f, 22.0f));
    add_box(body, o + glm::vec3(-16.0f, 226.0f, -16.0f), o + glm::vec3(16.0f, 276.0f, 16.0f));
    add_box(body, o + glm::vec3(-9.0f, 276.0f, -9.0f), o + glm::vec3(9.0f, 300.0f, 9.0f));
    add_box(body, o + glm::vec3(-1.2f, 300.0f, -1.2f), o + glm::vec3(1.2f, 336.0f, 1.2f));
    game::LevelMesh bands;                             // every fourth metre a floor's windows, a hand proud of the wall
    bands.fallback = glm::vec3(0.9f, 0.8f, 0.6f); bands.emissive = glm::vec3(1.6f, 1.35f, 0.95f); bands.full_emissive = true; bands.relief = 0.0f;
    for (int f = 2; f < 68; ++f) {
        const float y = 4.0f * float(f) + 1.2f;
        const float r = y < 226.0f ? 22.0f : 16.0f;
        if (f % 7 == 3) continue;                      // (a dark floor now and then)
        add_box(bands, o + glm::vec3(-r - 0.12f, y, -r + 1.5f), o + glm::vec3(-r, y + 1.6f, r - 1.5f));
        add_box(bands, o + glm::vec3(r, y, -r + 1.5f), o + glm::vec3(r + 0.12f, y + 1.6f, r - 1.5f));
        add_box(bands, o + glm::vec3(-r + 1.5f, y, -r - 0.12f), o + glm::vec3(r - 1.5f, y + 1.6f, -r));
        add_box(bands, o + glm::vec3(-r + 1.5f, y, r), o + glm::vec3(r - 1.5f, y + 1.6f, r + 0.12f));
    }
    game::LevelMesh beacon;
    beacon.fallback = glm::vec3(1.0f, 0.1f, 0.05f); beacon.emissive = glm::vec3(6.0f, 0.3f, 0.15f); beacon.full_emissive = true; beacon.lit_by_day = true; beacon.relief = 0.0f;
    add_box(beacon, o + glm::vec3(-0.9f, 336.0f, -0.9f), o + glm::vec3(0.9f, 337.6f, 0.9f));
    for (int k = 0; k < 4; ++k) {
        const glm::vec3 c = o + glm::vec3((k & 1) ? 21.0f : -21.0f, 226.0f, (k & 2) ? 21.0f : -21.0f);
        add_box(beacon, c - glm::vec3(0.7f, 0.0f, 0.7f), c + glm::vec3(0.7f, 1.4f, 0.7f));
    }
    for (const game::LevelMesh* lm : { &body, &bands, &beacon }) {
        landmark_parts_.push_back(make_mesh_part(*lm));
        landmark_box_.push_back({ lm->bmin, lm->bmax });
    }
    log::infof("[landmark] a tower 300 m high at home (%.0f, %.0f), ground %.1f m: %.1f km from the launch pad, %zu parts",
               double(hx), double(hz), double(ground), double(std::hypot(hx - kLaunchSiteX, hz - kLaunchSiteZ)) * 0.001, landmark_parts_.size());
}

void VulkanEngine::destroy_landmarks() {
    destroy_mesh_parts(landmark_parts_);
    landmark_box_.clear();
}

// The parts, where they are in the engine's coordinates now.
void VulkanEngine::landmark_parts(std::vector<const CastleMeshGpu*>& out) {
    if (landmark_parts_.empty()) return;
    const globe::Chart& C = globe::current();
    if (C.high || C.site >= 0) return;                 // (from orbit and inside another site's own chart: not yet)
    const glm::dvec2 p = C.home ? glm::dvec2(landmark_home_.x, landmark_home_.z)
                                : globe::ring_now().to_chart(glm::dvec2(landmark_home_.x, landmark_home_.z));
    const glm::vec3 shift(float(p.x - double(landmark_home_.x)), 0.0f, float(p.y - double(landmark_home_.z)));
    const glm::mat4 xf = glm::translate(glm::mat4(1.0f), shift);
    for (size_t i = 0; i < landmark_parts_.size(); ++i) {
        CastleMeshGpu& g = landmark_parts_[i];
        g.xf_prev = landmark_placed_ ? g.xf : xf;
        g.xf = xf;
        g.bmin = landmark_box_[i].first + shift; g.bmax = landmark_box_[i].second + shift;
        out.push_back(&g);
    }
    landmark_placed_ = true;
    if (static const bool lg = std::getenv("VIBE_LOG_LANDMARKS") != nullptr; lg && frame_number_ % 240 == 0)
        log::infof("[landmark] the tower is %.1f km from the eye, at (%.0f, %.0f) of the engine's coordinates", double(glm::distance(player_.eye_position(), landmark_home_ + shift)) * 0.001, p.x, p.y);
}

}  // namespace vibe
