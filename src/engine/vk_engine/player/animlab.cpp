// THE ANIMATION LAB (2026-12-12, agent "animlab"; docs/animation/animlab.md). The real game - the same renderer, the
// same player controller and animation runtime - started with `--animlab` (or VIBE_ANIMLAB=1) on a floor of its own:
// a metre grid, a 10 and a 20 degree ramp, stairs, target dummies at 5 / 15 / 30 m. The owner walks, runs, aims and
// shoots there by hand; scripted scenarios (game/animlab_script.h) drive the same input; every frame the body's gait is
// measured (anim/gait_metrics.h) and shown, and each scenario's numbers are written to a CSV line and the log.
//
// What it hooks into (one line each): main.cpp (the flag, the start-up preset), world.cpp init_world (the floor),
// game_loop_test.cpp (the script's input, the keys), player_body.cpp (the metrics after the pose), world_render.cpp
// compute_frame_view (the lab's cameras), vk_engine.cpp (the overlay), settings.cpp (a lab run never saves settings).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/player/mbricks_player.h"
#include "engine/vk_engine/player/animlab.h"
#include "anim/character_animator.h"
#include "anim/gait_metrics.h"
#include "game/animlab_layout.h"
#include "game/animlab_script.h"
#include "engine/log.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC           // (as screenshot.cpp: each user keeps its own static copy)
#pragma warning(push, 0)
#include <stb_image_write.h>
#pragma warning(pop)
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace vibe {

namespace lab = game::animlab;
namespace gm = anim::gait;

// ---------------------------------------------------------------------------------------------------------------------
// The start-up preset: what the lab does not need. Only switches that leave the ground and the roads as they are (a
// switch that changes the ground would make the caches be built again: a slower start, not a faster one). A switch the
// caller has set already is left as it is.
void animlab_preset_env() {
    static const char* kOff[] = {
        "VIBE_NO_NPC", "VIBE_NO_PLACE_PACKAGES", "VIBE_NO_BEACH", "VIBE_NO_QUARRY", "VIBE_NO_SHARKS", "VIBE_NO_MINIGAMES",
        "VIBE_NO_GARDEN", "VIBE_NO_LANDMARKS", "VIBE_NO_WORLD_VEG", "VIBE_NO_CROWD", "VIBE_NO_COMMUTE", "VIBE_NO_MORE_JEEPS",
        "VIBE_NO_ROCK_FORMATIONS", "VIBE_NO_NET",
    };
    for (const char* k : kOff) if (!std::getenv(k)) _putenv_s(k, "1");
    if (!std::getenv("VIBE_ANIMLAB")) _putenv_s("VIBE_ANIMLAB", "1");
}

namespace {

bool lab_on() { static const bool on = std::getenv("VIBE_ANIMLAB") != nullptr; return on; }

const char* kCamNames[4] = { "game (over the shoulder)", "side", "top", "orbit" };

struct Result {
    std::string name;
    float seconds = 0, speed = 0, slide = 0, slide_worst = 0, planted = 0, hip_rms = 0, hip_p2p = 0, switches = 0, flips = 0, pop = 0;
    std::string pop_joint;
    float mbricks = 0, aim = 0, aim_worst = 0;
    int aim_n = 0;
    std::string clip;
};

struct LabState {
    glm::vec3 origin{0.0f};             // the floor's top middle, in the world
    bool placed = false;
    // the script
    std::vector<int> queue;             // scenarios still to run (indices into lab::scenarios())
    bool scripted = false;              // started with a list (VIBE_ANIMLAB=<names>): the run ends after it
    int  cur = -1;                      // the scenario running, -1 none
    float t = 0.0f;                     // s since it began (< kSettle: settling)
    bool started = false;               // the lab's first frame done (settings, spot)
    int  start_frame = -1;
    int  next_manual = 0;               // F6's next scenario
    // the camera and the overlay
    int cam = 0;                        // 0 game, 1 side, 2 top, 3 orbit
    float orbit = 0.0f;
    bool help = true;
    bool keys_prev[8] = {};
    // capture
    bool capture = false;
    int  cap_view = -1;                 // 1 side, 0 the shoulder while a strip is taken
    float cap_next = 0.0f;
    int  cap_n = 0;
    std::vector<std::string> cap_files[2];
    std::string out = "build/trshot/animlab";
    // measuring
    gm::Report rep;
    std::vector<glm::vec3> joints;
    int j_hips = -1, j_feet[2] = { -1, -1 };
    std::vector<int> j_pop;
    std::vector<std::string> j_pop_names;
    std::string clip;
    std::vector<Result> results;
    float free_t = 0.0f;
    bool finished = false;
};
LabState* g_lab = nullptr;
LabState& L() { if (!g_lab) g_lab = new LabState(); return *g_lab; }

void reset_report(LabState& s) { s.rep = gm::Report{}; }

Result make_result(const LabState& s, const char* name) {
    const gm::Report& r = s.rep;
    Result o;
    o.name = name;
    o.seconds = float(r.seconds); o.speed = r.mean_speed();
    o.slide = r.slide.mean_cm_s(); o.slide_worst = r.slide.worst; o.planted = r.slide.planted_pct();
    o.hip_rms = r.hips.rms_cm(); o.hip_p2p = r.hips.p2p_cm();
    o.switches = r.switches.per_s(); o.flips = r.flips.per_s();
    o.pop = r.pop.worst;
    o.pop_joint = r.pop.worst_joint >= 0 && r.pop.worst_joint < int(s.j_pop_names.size()) ? s.j_pop_names[size_t(r.pop.worst_joint)] : "-";
    o.mbricks = r.mbricks.pct();
    o.aim = r.aim.mean(); o.aim_worst = r.aim.worst; o.aim_n = r.aim.n;
    o.clip = s.clip;
    return o;
}

void write_result(const LabState& s, const Result& o) {
    const std::string path = s.out + ".csv";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    const bool fresh = !std::filesystem::exists(path, ec);
    if (FILE* f = std::fopen(path.c_str(), "a")) {
        if (fresh) std::fprintf(f, "scenario,seconds,speed_m_s,slide_cm_s,slide_worst_cm_s,planted_pct,hip_rms_cm,hip_p2p_cm,switches_per_s,flips_per_s,pop_cm,pop_joint,mbricks_pct,aim_err_deg,aim_err_worst_deg,last_clip\n");
        std::fprintf(f, "%s,%.2f,%.2f,%.1f,%.1f,%.0f,%.2f,%.2f,%.2f,%.2f,%.2f,%s,%.0f,%.2f,%.2f,%s\n", o.name.c_str(), double(o.seconds), double(o.speed),
                     double(o.slide), double(o.slide_worst), double(o.planted), double(o.hip_rms), double(o.hip_p2p), double(o.switches), double(o.flips),
                     double(o.pop), o.pop_joint.c_str(), double(o.mbricks), double(o.aim), double(o.aim_worst), o.clip.c_str());
        std::fclose(f);
    }
    log::infof("[animlab] result %s: %.1f s, %.2f m/s; foot slide %.1f cm/s (worst %.0f, planted %.0f %%); hips sway %.2f cm rms (%.1f p2p); "
               "matcher %.2f switches/s, mirror %.2f flips/s; pose pop %.1f cm (%s); MotionBricks %.0f %%; barrel to crosshair %.2f deg (worst %.2f); clip %s",
               o.name.c_str(), double(o.seconds), double(o.speed), double(o.slide), double(o.slide_worst), double(o.planted), double(o.hip_rms), double(o.hip_p2p),
               double(o.switches), double(o.flips), double(o.pop), o.pop_joint.c_str(), double(o.mbricks), double(o.aim), double(o.aim_worst), o.clip.c_str());
}

// The frames of a capture window as one strip: 6 x 2, each a third of the picture (box filtered).
void write_strip(const std::vector<std::string>& files, const std::string& out) {
    if (files.empty()) return;
    int w = 0, h = 0, c = 0;
    std::vector<std::vector<unsigned char>> imgs;
    for (const std::string& f : files) {
        int iw = 0, ih = 0, ic = 0;
        unsigned char* p = stbi_load(f.c_str(), &iw, &ih, &ic, 3);
        if (!p) continue;
        if (w == 0) { w = iw; h = ih; c = 3; }
        if (iw == w && ih == h) imgs.emplace_back(p, p + size_t(w) * h * 3);
        stbi_image_free(p);
    }
    if (imgs.empty() || w < 3 || h < 3) return;
    (void)c;
    const int sw = w / 3, sh = h / 3, cols = 6, rows = int((imgs.size() + cols - 1) / cols);
    std::vector<unsigned char> strip(size_t(sw) * cols * sh * rows * 3, 0);
    for (size_t k = 0; k < imgs.size(); ++k) {
        const int ox = int(k % cols) * sw, oy = int(k / cols) * sh;
        for (int y = 0; y < sh; ++y)
            for (int x = 0; x < sw; ++x)
                for (int ch = 0; ch < 3; ++ch) {
                    int sum = 0;
                    for (int dy = 0; dy < 3; ++dy) for (int dx = 0; dx < 3; ++dx) sum += imgs[k][(size_t(y * 3 + dy) * w + size_t(x * 3 + dx)) * 3 + ch];
                    strip[(size_t(oy + y) * sw * cols + size_t(ox + x)) * 3 + ch] = (unsigned char)(sum / 9);
                }
    }
    stbi_write_png(out.c_str(), sw * cols, sh * rows, 3, strip.data(), sw * cols * 3);
    log::infof("[animlab] strip %s (%zu frames)", out.c_str(), imgs.size());
}

}  // namespace

bool animlab_active() { return lab_on(); }

// ---------------------------------------------------------------------------------------------------------------------
// The floor: meshes (drawn as the castle's parts are), collider boxes, sloping pads - laid over the sea where it can (a
// plain horizon, nothing streams in round it), else over the lowest ground of a few candidates.
void VulkanEngine::animlab_build_world() {
    if (!lab_on()) return;
    LabState& S = L();
    static const glm::vec2 kCand[] = { { 2700.0f, 300.0f }, { 2700.0f, 900.0f }, { 3000.0f, 0.0f }, { 3200.0f, 600.0f }, { 2500.0f, -500.0f }, { -2500.0f, 0.0f } };
    float best = 1e9f; glm::vec2 at = kCand[0];
    for (const glm::vec2& c : kCand) {
        float mx = -1e9f;
        for (int i = -4; i <= 4; ++i) for (int j = -4; j <= 4; ++j) mx = std::max(mx, sample_terrain_height(c.x + 11.0f * float(i), c.y + 11.0f * float(j)));
        if (mx < best) { best = mx; at = c; }
        if (mx < rt_.water_level - 3.0f) break;
    }
    const float top = std::max(best, rt_.water_level) + 5.0f;
    S.origin = glm::vec3(at.x, top, at.y);
    if (const char* e = std::getenv("VIBE_ANIMLAB_AT")) std::sscanf(e, "%f,%f,%f", &S.origin.x, &S.origin.y, &S.origin.z);      // VIBE_ANIMLAB_AT=<x>,<y>,<z>: the lab's floor (its top middle) there instead
    const glm::vec3 O = S.origin;

    std::vector<lab::Box> boxes; std::vector<lab::Pad> pads;
    lab::layout(boxes, pads);
    auto colour = [](lab::Paint p) {
        switch (p) {
            case lab::Paint::Floor: return glm::vec3(0.50f, 0.50f, 0.48f);
            case lab::Paint::Grid:  return glm::vec3(0.08f, 0.08f, 0.09f);
            case lab::Paint::Rail:  return glm::vec3(0.25f, 0.32f, 0.42f);
            case lab::Paint::Ramp:  return glm::vec3(0.62f, 0.55f, 0.45f);
            case lab::Paint::Stair: return glm::vec3(0.66f, 0.64f, 0.60f);
            case lab::Paint::Post:  return glm::vec3(0.15f, 0.15f, 0.15f);
            case lab::Paint::Dummy: return glm::vec3(0.85f, 0.40f, 0.10f);
        }
        return glm::vec3(0.5f);
    };
    game::LevelMesh meshes[7];
    for (int k = 0; k < 7; ++k) { meshes[k].tint = colour(lab::Paint(k)); meshes[k].fallback = meshes[k].tint; meshes[k].relief = 0.0f; }
    auto quad = [](game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {      // a b c d counter-clockwise seen from outside
        glm::vec3 g = glm::cross(b - a, c - a);
        if (glm::dot(g, g) < 1e-12f) g = glm::cross(c - a, d - a);      // (a corner of a ramp's side: the quad is a triangle)
        const glm::vec3 n = glm::normalize(g);
        const uint32_t i0 = uint32_t(m.verts.size());
        for (const glm::vec3& p : { a, b, c, d }) {
            m.verts.push_back({ p, n, p.x + p.y * 0.5f, p.z + p.y * 0.5f });
            m.bmin = glm::min(m.bmin, p); m.bmax = glm::max(m.bmax, p);
        }
        for (uint32_t i : { 0u, 1u, 2u, 0u, 2u, 3u }) m.idx.push_back(i0 + i);
    };
    auto box = [&](game::LevelMesh& m, glm::vec3 lo, glm::vec3 hi) {
        const glm::vec3 p[8] = { { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z },
                                 { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } };
        quad(m, p[4], p[7], p[6], p[5]);      // top
        quad(m, p[0], p[1], p[2], p[3]);      // bottom
        quad(m, p[3], p[2], p[6], p[7]);      // +z
        quad(m, p[1], p[0], p[4], p[5]);      // -z
        quad(m, p[2], p[1], p[5], p[6]);      // +x
        quad(m, p[0], p[3], p[7], p[4]);      // -x
    };
    for (const lab::Box& b : boxes) {
        world_.aabbs.push_back(collision::AABB{ O + b.lo, O + b.hi });
        if (b.paint != lab::Paint::Ramp) box(meshes[int(b.paint)], O + b.lo, O + b.hi);      // (the ramps' boxes are under the ramp's surface: it is drawn below)
    }
    for (const lab::Pad& p : pads) drive_pads_.push_back({ O.x + p.x0, O.z + p.z0, O.x + p.x1, O.z + p.z1, O.y + p.h0, O.y + p.h1 });
    // the ramps' surfaces and sides
    for (const lab::Ramp& r : lab::kRamps) {
        game::LevelMesh& m = meshes[int(lab::Paint::Ramp)];
        const float h = lab::ramp_rise(r), xs[4] = { 0.0f, r.run, r.run + r.top, 2.0f * r.run + r.top }, ys[4] = { 0.0f, h, h, 0.0f };
        for (int i = 0; i < 3; ++i) {
            const glm::vec3 a = O + glm::vec3(xs[i], ys[i], r.z1), b = O + glm::vec3(xs[i + 1], ys[i + 1], r.z1);
            const glm::vec3 c = O + glm::vec3(xs[i + 1], ys[i + 1], r.z0), d = O + glm::vec3(xs[i], ys[i], r.z0);
            quad(m, a, b, c, d);                                                                   // the walked surface
            quad(m, O + glm::vec3(xs[i], 0.0f, r.z1), O + glm::vec3(xs[i + 1], 0.0f, r.z1), b, a);  // the +z side
            quad(m, O + glm::vec3(xs[i + 1], 0.0f, r.z0), O + glm::vec3(xs[i], 0.0f, r.z0), d, c);  // the -z side
        }
    }
    // the metre grid: lines 2 cm wide (every fifth 5 cm), 4 mm over the floor (drawn only: the floor box is the collider)
    {
        game::LevelMesh& m = meshes[int(lab::Paint::Grid)];
        const float y = 0.004f, e = lab::kHalf - lab::kRailW;
        for (int i = -int(e); i <= int(e); ++i) {
            const float w = (i % 5 == 0) ? 0.025f : 0.01f, v = float(i);
            quad(m, O + glm::vec3(v - w, y, e), O + glm::vec3(v + w, y, e), O + glm::vec3(v + w, y, -e), O + glm::vec3(v - w, y, -e));
            quad(m, O + glm::vec3(-e, y, v + w), O + glm::vec3(e, y, v + w), O + glm::vec3(e, y, v - w), O + glm::vec3(-e, y, v - w));
        }
    }
    int parts = 0;
    for (auto& m : meshes) if (!m.idx.empty()) { world_.meshes.push_back(std::move(m)); ++parts; }
    S.placed = true;
    log::infof("[animlab] the lab's floor at (%.1f, %.2f, %.1f) (ground under it at most %.1f, sea %.1f): %zu boxes, %zu sloping pads, %d mesh parts",
               double(O.x), double(O.y), double(O.z), double(best), double(rt_.water_level), boxes.size(), pads.size(), parts);
}

// ---------------------------------------------------------------------------------------------------------------------
// Every frame before the game reads the input: the lab's keys, the script's input, the spot.
void VulkanEngine::animlab_input(InputFrame& in) {
    if (!lab_on() || !L().placed || state_ != State::Playing) return;
    LabState& S = L();
    const float dt = std::clamp(last_frame_dt_, 0.0f, 0.1f);
    auto put = [&](const lab::Spot& sp) {
        player_.position = S.origin + glm::vec3(sp.xz.x, 0.9f + 0.03f, sp.xz.y);
        player_.velocity = glm::vec3(0.0f);
        player_.yaw = sp.yaw; player_.pitch = 0.0f;
        player_.on_ground = false; player_.vault = {};
        prev_player_position_ = player_.position;
    };
    auto begin = [&](int k) {
        S.cur = k; S.t = 0.0f; S.cap_view = -1; S.cap_files[0].clear(); S.cap_files[1].clear();
        put(lab::scenarios()[size_t(k)].spot);
        log::infof("[animlab] scenario %s: %s (%.1f s)", lab::scenarios()[size_t(k)].name, lab::scenarios()[size_t(k)].what, double(lab::duration(lab::scenarios()[size_t(k)])));
    };
    if (!S.started) {
        S.started = true;
        S.start_frame = int(frame_number_);
        if (const char* o = std::getenv("VIBE_ANIMLAB_OUT")) S.out = o;      // VIBE_ANIMLAB_OUT=<path prefix>: where the lab writes <prefix>.csv and its strips <prefix>_<scenario>_<view>.png (build/trshot/animlab)
        { const char* c = std::getenv("VIBE_ANIMLAB_CAPTURE"); S.capture = c && *c && std::strcmp(c, "0") != 0; }      // VIBE_ANIMLAB_CAPTURE=1: each scenario also writes two strips of 12 frames over a second, from the side and over the shoulder (and the frames themselves)
        std::string bad;
        S.queue = lab::parse_list(std::getenv("VIBE_ANIMLAB"), &bad);      // VIBE_ANIMLAB=1 | all | <scenario>,...: start in the animation lab (as --animlab); with names: run those scenarios one after the other, then end a timed run
        if (!bad.empty()) log::warnf("[animlab] unknown scenarios: %s", bad.c_str());
        S.scripted = !S.queue.empty();
        rt_.day_night_enabled = false; rt_.time_of_day = 13.0f; rt_.weather_enabled = false;      // (plain midday light; a lab run never saves settings)
        game_.third_person = true;
        weapon_ = 2; holstered_ = false;
        put(lab::kRunSpot);
        log::infof("[animlab] the lab: %zu scenarios queued; keys F4 help, F5 camera, F6 next scenario (shift: all), F7 stop / reset, F8 capture", S.queue.size());
    }
    // the lab's own keys (edges): F4 help, F5 camera, F6 next scenario / shift all, F7 stop and reset the numbers, F8 capture
    GLFWwindow* w = window_ ? window_->handle() : nullptr;
    const int keys[5] = { GLFW_KEY_F4, GLFW_KEY_F5, GLFW_KEY_F6, GLFW_KEY_F7, GLFW_KEY_F8 };
    for (int i = 0; i < 5; ++i) {
        const bool d = w && glfwGetKey(w, keys[i]) == GLFW_PRESS;
        if (d && !S.keys_prev[i]) {
            const bool shift = glfwGetKey(w, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(w, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
            if (i == 0) S.help = !S.help;
            if (i == 1) { S.cam = (S.cam + 1) % 4; log::infof("[animlab] camera: %s", kCamNames[S.cam]); }
            if (i == 2) {
                S.queue.clear();
                if (shift) { for (size_t k = 0; k < lab::scenarios().size(); ++k) S.queue.push_back(int(k)); }
                else { S.queue.push_back(S.next_manual); S.next_manual = (S.next_manual + 1) % int(lab::scenarios().size()); }
                S.cur = -1;
            }
            if (i == 3) { S.cur = -1; S.queue.clear(); reset_report(S); S.free_t = 0.0f; }
            if (i == 4) { S.capture = !S.capture; log::infof("[animlab] capture %s", S.capture ? "on" : "off"); }
        }
        S.keys_prev[i] = d;
    }
    // the script: settle at the spot, then the steps, then the result and the next
    if (S.cur < 0 && !S.queue.empty() && int(frame_number_) - S.start_frame > 30) {
        const int k = S.queue.front();
        S.queue.erase(S.queue.begin());
        begin(k);
    }
    if (S.cur >= 0) {
        const lab::Scenario& sc = lab::scenarios()[size_t(S.cur)];
        const float st = S.t - lab::kSettle;
        if (st >= 0.0f && S.t - dt < lab::kSettle) reset_report(S);          // (the numbers count from the first step)
        const lab::Cmd c = lab::sample(sc, std::max(st, 0.0f));
        const bool settling = st < 0.0f;
        in.fwd = !settling && c.ay > 0.05f; in.back = !settling && c.ay < -0.05f;
        in.right = !settling && c.ax > 0.05f; in.left = !settling && c.ax < -0.05f;
        in.move_x = settling ? 0.0f : c.ax; in.move_y = settling ? 0.0f : c.ay;
        in.sprint = !settling && c.sprint;
        in.alt_fire_held = c.aim;
        in.fire_held = !settling && c.fire; in.fire = in.fire_held;
        in.jump = false; in.crawl = false;
        in.mouse_dx = in.mouse_dy = 0.0; in.look_x = in.look_y = 0.0f;
        player_.yaw = sc.spot.yaw + c.yaw;
        player_.pitch = c.pitch;
        // capture: from the side over [2, 3) s of the steps, over the shoulder over [3.25, 4.25) - 12 frames each; each
        // camera is in place a few frames before its first picture (a cut smears the first frames: the temporal filters)
        const float dur = lab::duration(sc);
        const float c0 = std::min(2.0f, std::max(0.2f, dur - 2.5f));
        if (S.capture && !settling) {
            const int view = (st >= c0 - 0.2f && st < c0 + 1.0f) ? 1 : (st >= c0 + 1.0f && st < c0 + 2.25f) ? 0 : -1;
            if (view != S.cap_view) { S.cap_view = view; S.cap_next = view == 1 ? c0 : c0 + 1.25f; S.cap_n = 0; }
            if (view >= 0 && st >= S.cap_next && S.cap_n < 12 && pending_screenshot_path_.empty()) {
                char p[512];
                std::snprintf(p, sizeof(p), "%s_%s_%s_%02d.png", S.out.c_str(), sc.name, view == 1 ? "side" : "shoulder", S.cap_n);
                pending_screenshot_path_ = p;
                S.cap_files[view].push_back(p);
                ++S.cap_n; S.cap_next += 1.0f / 12.0f;
            }
        } else S.cap_view = -1;
        S.t += dt;
        if (st >= dur) {
            const Result r = make_result(S, sc.name);
            S.results.push_back(r);
            write_result(S, r);
            if (!S.cap_files[1].empty()) write_strip(S.cap_files[1], S.out + "_" + sc.name + "_side.png");
            if (!S.cap_files[0].empty()) write_strip(S.cap_files[0], S.out + "_" + sc.name + "_shoulder.png");
            S.cur = -1;
            if (S.queue.empty() && S.scripted && !S.finished) {
                S.finished = true;
                log::infof("[animlab] all scenarios done");
                // a timed run (run.sh): its picture now (the overlay with every result), and the end soon after
                if (opts_.max_frames > 0 && !opts_.screenshot_path.empty()) {
                    opts_.screenshot_after_frames = int(frame_number_) + 20;
                    opts_.max_frames = opts_.screenshot_after_frames + 20;
                } else if (opts_.max_frames > 0) opts_.max_frames = int(frame_number_) + 5;
            }
        }
    } else {
        S.free_t += dt;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// After the player's pose: the numbers of this frame.
void VulkanEngine::animlab_after_pose() {
    if (!lab_on() || !L().placed || !body_animator_ || !anim_set_.runtime) return;
    LabState& S = L();
    if (S.cur >= 0 && S.t < lab::kSettle) return;             // (settling at the spot: not measured)
    const float dt = std::clamp(last_frame_dt_, 0.0f, 0.1f);
    const anim::IAnimationRuntime& rt = *anim_set_.runtime;
    if (S.j_hips < 0) {
        const anim::SkeletonDef& sk = rt.skeleton();
        S.j_hips = sk.find("Hips"); S.j_feet[0] = sk.find("LeftFoot"); S.j_feet[1] = sk.find("RightFoot");
        for (const char* n : { "Hips", "Spine2", "Neck", "Head", "LeftArm", "RightArm", "LeftForeArm", "RightForeArm", "LeftHand", "RightHand",
                               "LeftUpLeg", "RightUpLeg", "LeftLeg", "RightLeg", "LeftFoot", "RightFoot" })
            if (const int j = sk.find(n); j >= 0) { S.j_pop.push_back(j); S.j_pop_names.emplace_back(n); }
    }
    const auto m = body_animator_->model();
    const anim::AnimDebug& d = body_animator_->debug();
    gm::Report& R = S.rep;
    R.seconds += dt; ++R.frames;
    R.speed_sum += glm::length(glm::vec2(player_.velocity.x, player_.velocity.z));
    const float feet_y = player_.position.y - 0.9f;
    for (int k = 0; k < 2; ++k) {
        const int j = S.j_feet[k];
        if (j < 0 || size_t(j) >= m.size()) continue;
        const glm::vec3 p(body_model_ * glm::vec4(glm::vec3(m[size_t(j)][3]), 1.0f));
        R.slide.add(k, p, anim_ground_height(p.x, p.z, feet_y), d.contact[k], dt);
    }
    if (S.j_hips >= 0 && size_t(S.j_hips) < m.size()) R.hips.add(m[size_t(S.j_hips)][3].x);
    R.switches.add_count(d.switches, dt);
    R.flips.add_flag(d.mirrored, dt);
    S.joints.clear();
    for (int j : S.j_pop) if (size_t(j) < m.size()) S.joints.push_back(glm::vec3(m[size_t(j)][3]));
    R.pop.add(S.joints, dt);
    R.mbricks.add(mbricks_player::policy_now().model);
    const bool aiming = S.cur >= 0 ? lab::sample(lab::scenarios()[size_t(S.cur)], S.t - lab::kSettle).aim : body_aim_;
    if (aiming) {
        glm::vec3 target;
        if (!tps_aim_target(target)) target = view_aim_point(player_.eye_position(), player_.forward());
        const glm::vec3 mz(body_model_ * glm::vec4(body_animator_->muzzle_position(), 1.0f));
        const glm::vec3 md = glm::mat3(body_model_) * body_animator_->muzzle_direction();
        R.aim.add(gm::angle_to_deg(mz, md, target));
    }
    S.clip = d.clip >= 0 ? rt.clip(d.clip).name : std::string("-");
}

// ---------------------------------------------------------------------------------------------------------------------
// The lab's cameras (compute_frame_view): side, top, orbit round the body's centre; false = the game's own.
bool VulkanEngine::animlab_view(glm::vec3 body, glm::vec3& eye, glm::mat4& view) {
    if (!lab_on() || !g_lab || state_ != State::Playing) return false;
    LabState& S = L();
    const int cam = S.cap_view >= 0 ? S.cap_view : S.cam;
    if (cam == 0) return false;
    const float base = S.cur >= 0 ? lab::scenarios()[size_t(S.cur)].spot.yaw : player_.yaw;
    const glm::vec3 f(std::sin(base), 0.0f, -std::cos(base)), r(std::cos(base), 0.0f, std::sin(base));
    const glm::vec3 c = body + glm::vec3(0.0f, 0.05f, 0.0f);
    if (cam == 1) eye = c + r * 4.6f + glm::vec3(0.0f, 0.15f, 0.0f);
    else if (cam == 2) eye = c + glm::vec3(0.0f, 8.0f, 0.0f) - f * 2.5f;
    else {
        S.orbit += std::clamp(last_frame_dt_, 0.0f, 0.1f) * glm::radians(25.0f);
        eye = c + glm::vec3(std::sin(S.orbit) * 4.2f, 0.9f, std::cos(S.orbit) * 4.2f);
    }
    const glm::dvec3 e(eye);
    view = glm::mat4(glm::lookAt(e, glm::dvec3(c), glm::dvec3(0.0, 1.0, 0.0)));
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The overlay: help, the live numbers, the results so far.
void VulkanEngine::animlab_overlay() {
    if (!lab_on() || !g_lab || !g_lab->placed) return;
    LabState& S = L();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    char line[320];
    const float lh = ImGui::GetTextLineHeight() + 2.0f;
    std::vector<std::pair<std::string, ImU32>> lines;
    const ImU32 white = IM_COL32(240, 240, 240, 255), dim = IM_COL32(170, 200, 255, 255), head = IM_COL32(255, 210, 120, 255);
    auto add = [&](ImU32 col) { lines.emplace_back(line, col); };
    if (S.cur >= 0) {
        const lab::Scenario& sc = lab::scenarios()[size_t(S.cur)];
        std::snprintf(line, sizeof(line), "ANIMATION LAB  scenario %s  %.1f / %.1f s%s", sc.name, double(std::max(S.t - lab::kSettle, 0.0f)), double(lab::duration(sc)),
                      S.t < lab::kSettle ? "  (settling)" : "");
    } else std::snprintf(line, sizeof(line), "ANIMATION LAB  free play %.1f s  (F7 resets the numbers)", double(S.free_t));
    add(head);
    const Result r = make_result(S, "");
    std::snprintf(line, sizeof(line), "clip %s   speed %.2f m/s   camera: %s%s", S.clip.c_str(), double(glm::length(glm::vec2(player_.velocity.x, player_.velocity.z))),
                  kCamNames[S.cap_view >= 0 ? S.cap_view : S.cam], S.capture ? "   CAPTURE on" : "");
    add(white);
    std::snprintf(line, sizeof(line), "foot slide %.1f cm/s (worst %.0f, planted %.0f %%)   hips sway %.2f cm rms / %.1f p2p", double(r.slide), double(r.slide_worst), double(r.planted),
                  double(r.hip_rms), double(r.hip_p2p));
    add(white);
    std::snprintf(line, sizeof(line), "matcher %.2f switches/s   mirror %.2f flips/s   pose pop %.1f cm (%s)", double(r.switches), double(r.flips), double(r.pop), r.pop_joint.c_str());
    add(white);
    std::snprintf(line, sizeof(line), "MotionBricks %.0f %%   barrel to crosshair %.2f deg (worst %.2f, %d frames aimed)", double(r.mbricks), double(r.aim), double(r.aim_worst), r.aim_n);
    add(white);
    if (S.help) {
        lines.emplace_back("F4 help  F5 camera  F6 next scenario (shift: all)  F7 stop / reset  F8 capture strips", dim);
        lines.emplace_back("move WASD / stick, Shift sprint, right mouse aim, left mouse fire, T first / third person", dim);
        std::string names = "scenarios:";
        for (const auto& sc : lab::scenarios()) { names += ' '; names += sc.name; }
        lines.emplace_back(names, dim);
    }
    if (!S.results.empty()) {
        lines.emplace_back("scenario         m/s  slide cm/s  hips cm  sw/s  flip/s  pop cm  MB %  aim deg  last clip", head);
        for (const Result& o : S.results) {
            std::snprintf(line, sizeof(line), "%-15s %5.2f  %6.1f    %5.2f   %4.2f  %4.2f   %5.1f   %3.0f   %5.2f   %s", o.name.c_str(), double(o.speed), double(o.slide),
                          double(o.hip_rms), double(o.switches), double(o.flips), double(o.pop), double(o.mbricks), double(o.aim), o.clip.c_str());
            add(white);
        }
    }
    float wmax = 0.0f;
    for (const auto& l : lines) wmax = std::max(wmax, ImGui::CalcTextSize(l.first.c_str()).x);
    const float x = disp.x - wmax - 24.0f;
    float y = 18.0f;
    dl->AddRectFilled(ImVec2(x - 10.0f, y - 6.0f), ImVec2(disp.x - 12.0f, y + lh * float(lines.size()) + 6.0f), IM_COL32(0, 0, 0, 150), 6.0f);
    for (const auto& l : lines) {
        dl->AddText(ImVec2(x + 1.0f, y + 1.0f), IM_COL32(0, 0, 0, 220), l.first.c_str());
        dl->AddText(ImVec2(x, y), l.second, l.first.c_str());
        y += lh;
    }
}

}  // namespace vibe
