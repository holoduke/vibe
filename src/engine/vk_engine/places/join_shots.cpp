// THE ROAD JOINS' PICTURES AND NUMBERS (2026-12-04; the table and the ruler: engine/road_joins.h, tests [joins]).
//
// VIBE_JOIN_SHOTS=<light>[:<prefix>[:<only>[:<views>]]]   one run = one light, all joins of the table:
//   light   noon (12 h) | low (the sun under 12 degrees: 18.6 h) | night (23 h, a car's dipped beam standing on the
//           seam's line 6 m from its middle and shining along it) | wet (noon, the ground soaked) | list (the table to the log, no pictures)
//   prefix  the pictures are build/trshot/<prefix>_<join>_<light>_<view>.png (default "join")
//   only    joins whose name holds one of these (a,b,c); empty: all
//   views   which of x3 x8 l3 l8 top, as digits 0..4 (default 01234)
// For each picture a line "[join] shot ..." with the colour of the two patches 1 m either side of the seam, their
// difference in per cent, the sun's height (so a "low sun" picture that was noon is seen in the log) and the
// patches' corners in the picture. The camera is the held one (run with VIBE_TEST_HOLD, as run.sh does); the run
// ends after the last picture. tools/dev/joins.sh runs the four lights and prints the table.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/join_shots.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "engine/road_joins.h"
#include "engine/terrain.h"
#include "engine/vk_engine/road_join_fit.h"
#include "game/level.h"

#include <glm/geometric.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace vibe {

namespace road_joins {
namespace {
glm::vec2 xz(const glm::vec3& p) { return glm::vec2(p.x, p.z); }
glm::vec2 unit(glm::vec2 v, glm::vec2 or_else = glm::vec2(1.0f, 0.0f)) { const float l = glm::length(v); return l > 1e-5f ? v / l : or_else; }
}  // namespace

Net from_highway() {
    using highway::Junction;
    Net net;
    if (!highway::ready()) return net;
    net.jn = highway::junctions();
    net.jn_name.assign(net.jn.size(), std::string());
    struct Named { const char* name; int line; };
    const Named roads[] = { { "tower", highway::road_line("tower") }, { "hospital", highway::road_line("hospital") }, { "shoreside", highway::road_line("shoreside/access") },
                            { "depot", highway::road_line("works_depot/access") }, { "quarry", highway::road_line("quarry/haul") },
                            { "castle", highway::road_line("castle_lane") } };      // (the castle lane: its end at the car park is a kEnd record since 2026-12-10)
    for (const Named& nr : roads) {
        if (nr.line < 0 || nr.line >= highway::line_count()) continue;
        const std::vector<glm::vec3>& p = highway::line_points(nr.line);
        if (p.size() < 2) continue;
        Road R;
        R.name = nr.name; R.k = highway::line_width(nr.line);
        R.first.p = p[0]; R.first.dir = unit(xz(p[0]) - xz(p[1]));
        R.last.p = p.back(); R.last.dir = unit(xz(p.back()) - xz(p[p.size() - 2]));
        for (size_t r = 0; r < net.jn.size(); ++r) {
            const Junction& J = net.jn[r];
            if (!J.on) continue;
            if ((J.kind == Junction::kSideMouth || J.kind == Junction::kDirtMouth || J.kind == Junction::kLane) && J.line == nr.line) { R.mouth_record = true; if (J.kind == Junction::kSideMouth) net.jn_name[r] = nr.name; }
            // (a road's end record lies on the road's last stretch produced: the tower's is the slab's edge, 4 m on)
            if (J.kind == Junction::kEnd && net.jn_name[r].empty()) {
                const glm::vec2 q = J.j - xz(R.last.p);
                if (std::abs(glm::dot(q, glm::vec2(-R.last.dir.y, R.last.dir.x))) < 3.0f && std::abs(glm::dot(q, R.last.dir)) < 40.0f) net.jn_name[r] = nr.name;
            }
        }
        net.side.push_back(R);
    }
    // the interchange's ramps: each end, 12 m in - beside a road (a seam along the way) or in a road's lane (across it)
    for (int r = 0; r < 4; ++r) {
        static const char* const kRamp[4] = { "interchange/r1", "interchange/r2", "interchange/r4", "interchange/r3" };      // (ramp_line(r)'s order)
        const int li = highway::road_line(kRamp[r]);
        if (li < 0) continue;
        const std::vector<glm::vec3>& p = highway::line_points(li);
        if (p.size() < 8) continue;
        for (int e = 0; e < 2; ++e) {
            const size_t n = p.size();
            auto at = [&](size_t i) { return e == 0 ? p[i] : p[n - 1 - i]; };
            size_t i = 0; float gone = 0.0f;
            while (i + 2 < n && gone < 12.0f) { gone += glm::distance(xz(at(i)), xz(at(i + 1))); ++i; }
            const glm::vec3 Q = at(i), E = at(0);
            float d = 0.0f, h = 0.0f, s = 0.0f, dx = 0.0f, dz = 0.0f; int ml = -1;
            if (!highway::nearest(Q.x, Q.z, 30.0f, d, h, s, ml)) continue;
            float d1 = d, d2 = d; int l1 = ml, l2 = ml;
            highway::nearest(Q.x + 0.5f, Q.z, 30.0f, d1, h, s, l1); highway::nearest(Q.x, Q.z + 0.5f, 30.0f, d2, h, s, l2);
            dx = l1 == ml ? d1 - d : 0.0f; dz = l2 == ml ? d2 - d : 0.0f;
            const glm::vec2 lat = unit(glm::vec2(dx, dz) * (d < 0.0f ? -1.0f : 1.0f), glm::vec2(1.0f, 0.0f));      // (from the road's centre line toward the ramp)
            const float off = std::abs(d) * highway::line_width(ml);
            Foot F;
            F.name = "ramp" + std::to_string(r + 1) + (e == 0 ? "_foot_a" : "_foot_b");
            if (off < 4.6f) { F.across = true; F.p = E; F.n = unit(xz(E) - xz(at(1))); }
            else { F.p = glm::vec3(Q.x - lat.x * highway::line_width(li) * highway::kPaved, Q.y, Q.z - lat.y * highway::line_width(li) * highway::kPaved); F.n = lat; }
            net.feet.push_back(F);
        }
    }
    for (int i = 0; i < highway::span_count(); ++i) {
        int li = 0; float s0 = 0.0f, s1 = 0.0f;
        highway::span(i, li, s0, s1);
        for (int e = 0; e < 2; ++e) {
            SpanEnd S; glm::vec2 dir(1.0f, 0.0f);
            if (!highway::point_on(li, e == 0 ? s0 : s1, S.p, dir)) continue;
            S.dir = e == 0 ? -dir : dir; S.kind = highway::span_kind(i); S.line = li; S.first = e == 0;
            net.spans.push_back(S);
        }
    }
    // a seam that is none: the middle of a lane of the coast road, across the way - what the method itself shows
    { glm::vec3 cp(0.0f); glm::vec2 cd(1.0f, 0.0f); if (highway::point_along(150.0f, cp, cd)) { net.control = true; net.control_p = cp + glm::vec3(-cd.y, 0.0f, cd.x) * 1.9f; net.control_dir = cd; } }
    glm::vec3 lp(0.0f), ld(0.0f);
    bool castle_end = false;      // (the castle lane's end has its record now: the join is "castle_gate", fitted - not a plain lane_end)
    for (const std::string& nm : net.jn_name) castle_end = castle_end || nm == "castle";
    if (!castle_end && highway::lane_end(lp, ld)) { net.lane_end = true; net.lane_end_p = lp; net.lane_end_dir = unit(glm::vec2(ld.x, ld.z)); }
    return net;
}

}  // namespace road_joins

// A model's paving fitted at the joins (road_joins.h fit_weight): every vertex near a fitted join's seam goes down
// under the ground as it is drawn from close by. Called by whoever loads a model that reaches a road (rocket.cpp
// dress and the launch road, residential.cpp r_dress) with its vertices in the world's coordinates.
void road_joins::fit_mesh(game::LevelMesh& m, float water_level, int octaves) {
    if (!highway::ready() || m.verts.empty() || m.idx.size() < 3) return;
    static const std::vector<Join> joins = [] { std::vector<Join> f; for (const Join& j : table(from_highway())) if (j.half > 0.0f) f.push_back(j); return f; }();
    static const bool off = std::getenv("VIBE_NO_JOIN_FIT") != nullptr;      // VIBE_NO_JOIN_FIT=1: a model's paving lies on the road as its script laid it (the lip, to compare)
    if (off) return;
    for (const Join& j : joins) {
        bool any = false;
        for (const auto& v : m.verts) if (std::abs(v.p.y - j.p.y) < kFitReach + 0.9f && fit_weight(j, v.p.x, v.p.z) > 0.0f) { any = true; break; }
        if (!any) continue;
        std::vector<FitVert> fv(m.verts.size());
        for (size_t i = 0; i < fv.size(); ++i) { fv[i].p = m.verts[i].p; fv[i].n = m.verts[i].n; fv[i].u = m.verts[i].u; fv[i].v = m.verts[i].v; }
        int cuts = 0;
        for (float c : { kFitIn, 0.5f * (kFitIn + kFitOut), kFitOut }) cuts += fit_cut(j, c, fv, m.idx);
        m.verts.resize(fv.size());
        int n = 0;
        for (size_t i = 0; i < fv.size(); ++i) {
            glm::vec3 p = fv[i].p;
            const float w = std::abs(p.y - j.p.y) < kFitReach + 0.9f ? fit_weight(j, p.x, p.z) : 0.0f;
            if (w > 0.0f) {
                const float gh = world_ground_height(p.x, p.z, water_level, octaves);
                const float drawn = gh + std::max(0.0f, raymarch_ground_relief(p.x, p.z, gh, water_level));
                if (std::abs(p.y - drawn) <= kFitReach) { p.y -= w * std::max(0.0f, p.y - (drawn - kFitDeep)); ++n; }
            }
            m.verts[i].p = p; m.verts[i].n = fv[i].n; m.verts[i].u = fv[i].u; m.verts[i].v = fv[i].v;
        }
        if (n) log::infof("[join] fitted at %s: %d vertices of a model's paving go under the ground's road (%d faces cut)", j.name.c_str(), n, cuts);
    }
}

namespace {
struct JoinShots {

    bool on = false, init = false, done = false, list = false;
    std::string light = "noon", prefix = "join", only, views = "01234";
    float hour = 12.0f, wet = -1.0f;
    bool  beam = false;
    std::vector<road_joins::Join> joins;
    size_t ji = 0; int vi = 0;                 // the join, the index into `views`
    int   wait = 0;                            // frames at this pose
    double since = 0.0;                        // (wall clock at the move)
    bool  moved = false, asked = false;
    std::string path;                          // the picture asked for
    glm::vec3 corners[8]{};
    std::vector<glm::vec3> grid;               // the profile's points on the surface (road_joins.h kProfNU x kProfNV)
    glm::vec4 beam_pos{0.0f}, beam_dir{0.0f};
    float sun_elev = 0.0f;
};
JoinShots& S() { static JoinShots s; return s; }
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}  // namespace

float join_shots::wet() { return S().on ? S().wet : -1.0f; }

bool join_shots::beam(glm::vec4& pos, glm::vec4& dir, glm::vec4& col) {
    const JoinShots& s = S();
    if (!s.on || !s.beam || s.done || s.joins.empty()) return false;
    pos = s.beam_pos; dir = s.beam_dir;
    col = glm::vec4(glm::vec3(1.0f, 0.96f, 0.88f) * 52.0f, 2.0f);      // (jeep.cpp jeep_headlights: the dipped beam at night)
    return true;
}

void join_shots::measure(const uint8_t* rgb, uint32_t w, uint32_t h, const glm::mat4& vp, const std::string& path) {
    JoinShots& s = S();
    if (!s.on || !s.asked || path != s.path || s.ji >= s.joins.size()) return;
    glm::vec2 q[8];
    bool behind = false;
    for (int i = 0; i < 8; ++i) {
        const glm::vec4 c = vp * glm::vec4(s.corners[i], 1.0f);
        if (c.w < 0.05f) { behind = true; q[i] = glm::vec2(-1.0f); continue; }
        q[i] = glm::vec2((c.x / c.w * 0.5f + 0.5f) * float(w), (c.y / c.w * 0.5f + 0.5f) * float(h));
    }
    const road_joins::Stat a = behind ? road_joins::Stat{} : road_joins::patch_stat(rgb, int(w), int(h), q);
    const road_joins::Stat b = behind ? road_joins::Stat{} : road_joins::patch_stat(rgb, int(w), int(h), q + 4);
    const road_joins::Diff d = road_joins::differ(a, b);
    std::vector<float> lum(s.grid.size(), -1.0f);
    for (size_t i = 0; i < s.grid.size(); ++i) {
        const glm::vec4 c = vp * glm::vec4(s.grid[i], 1.0f);
        if (c.w > 0.05f) lum[i] = road_joins::pixel_lum(rgb, int(w), int(h), glm::vec2((c.x / c.w * 0.5f + 0.5f) * float(w), (c.y / c.w * 0.5f + 0.5f) * float(h)));
    }
    const road_joins::Seam sm = lum.size() == size_t(road_joins::kProfNU * road_joins::kProfNV) ? road_joins::seam_profile(lum.data()) : road_joins::Seam{};
    const road_joins::Join& J = s.joins[s.ji];
    const int v = s.views[size_t(s.vi)] - '0';
    log::infof("[join] shot %s %s %s | A %.1f %.1f %.1f sd %.1f n %d | B %.1f %.1f %.1f sd %.1f n %d | dlum %.1f dhue %.1f step %.1f line %.1f pn %d | sun %.1f | qa %.0f,%.0f %.0f,%.0f %.0f,%.0f %.0f,%.0f | qb %.0f,%.0f %.0f,%.0f %.0f,%.0f %.0f,%.0f | %s",
               J.name.c_str(), s.light.c_str(), road_joins::view_name(v),
               double(a.rgb[0]), double(a.rgb[1]), double(a.rgb[2]), double(a.sd), a.n, double(b.rgb[0]), double(b.rgb[1]), double(b.rgb[2]), double(b.sd), b.n,
               double(d.lum), double(d.hue), double(sm.step), double(sm.line), sm.n, double(s.sun_elev),
               double(q[0].x), double(q[0].y), double(q[1].x), double(q[1].y), double(q[2].x), double(q[2].y), double(q[3].x), double(q[3].y),
               double(q[4].x), double(q[4].y), double(q[5].x), double(q[5].y), double(q[6].x), double(q[6].y), double(q[7].x), double(q[7].y), path.c_str());
    s.asked = false; s.moved = false; s.wait = 0;
    if (++s.vi >= int(s.views.size())) { s.vi = 0; ++s.ji; }
}

void VulkanEngine::join_shots_tick() {
    static const char* env = std::getenv("VIBE_JOIN_SHOTS");      // VIBE_JOIN_SHOTS=<light>[:<prefix>[:<only>[:<views>]]]: the road joins' pictures and numbers (the top of join_shots.cpp; tools/dev/joins.sh)
    if (!env) return;
    JoinShots& s = S();
    if (s.done) return;
    if (!s.init) {
        if (!highway::ready() || frame_number_ < 30) return;
        if (terrain_rm_build_[0].valid()) return;      // (the full landscape shader is still being compiled: the simple one draws no road as it is - never a picture of a join with it)
        log::infof("[join] the full landscape shader is in: the pictures start");
        s.init = true; s.on = true;
        std::vector<std::string> part(1);
        for (const char* c = env; *c; ++c) { if (*c == ':') part.emplace_back(); else part.back().push_back(*c); }
        s.light = part[0];
        if (part.size() > 1 && !part[1].empty()) s.prefix = part[1];
        if (part.size() > 2) s.only = part[2];
        if (part.size() > 3 && !part[3].empty()) s.views = part[3];
        for (char& c : s.views) if (c < '0' || c > '4') c = '0';
        s.list = s.light == "list";
        s.hour = s.light == "low" ? 18.6f : s.light == "night" ? 23.0f : 12.0f;
        s.wet = s.light == "wet" ? 1.0f : -1.0f;
        s.beam = s.light == "night";
        const std::vector<road_joins::Join> all = road_joins::table(road_joins::from_highway());
        for (const road_joins::Join& j : all) {
            bool take = s.only.empty();
            for (size_t a = 0; a < s.only.size() && !take;) {
                size_t b = s.only.find(',', a); if (b == std::string::npos) b = s.only.size();
                take = b > a && j.name.find(s.only.substr(a, b - a)) != std::string::npos;
                a = b + 1;
            }
            log::infof("[join] table %-18s at (%.1f, %.2f, %.1f) across (%.2f, %.2f)  A %s | B %s%s", j.name.c_str(), double(j.p.x), double(j.p.y), double(j.p.z), double(j.n.x), double(j.n.y), j.a.c_str(), j.b.c_str(), take ? "" : "  (not in this run)");
            if (take) s.joins.push_back(j);
        }
        log::infof("[join] %zu joins in the table, %zu in this run, light %s (%.1f h), views %s", all.size(), s.joins.size(), s.light.c_str(), double(s.hour), s.views.c_str());
        if (s.list) s.joins.clear();
    }
    if (s.ji >= s.joins.size()) {
        s.done = true;
        if (!opts_.screenshot_path.empty()) opts_.screenshot_after_frames = int(frame_number_) + 2;
        if (opts_.max_frames >= 0) opts_.max_frames = int(frame_number_) + 30;
        log::infof("[join] done");
        return;
    }
    // the light, held
    rt_.day_night_enabled = true; rt_.weather_enabled = false; rt_.time_of_day = s.hour;
    // the surface at a place: what stands nearest the height the road has there (the land and the paved plots, a
    // bridge's or a flyover's deck, a ramp's sheet)
    auto surface = [&](float x, float z, float hint) {
        float best = people_ground(x, z);
        if (!(hint == hint)) return best;
        float h = 0.0f;
        if (highway::deck(x, z, h) && std::abs(h - hint) < std::abs(best - hint)) best = h;
        if (highway::ramp_at(x, z, 0.5f, h) && std::abs(h - hint) < std::abs(best - hint)) best = h;
        return best;
    };
    road_joins::Join& J = s.joins[s.ji];
    const int v = s.views[size_t(s.vi)] - '0';
    if (!s.moved) {
        if (s.vi == 0) J.p.y = surface(J.p.x, J.p.z, J.p.y);
        const glm::vec2 e = road_joins::view_eye_xz(J, v);
        const road_joins::Pose P = road_joins::view(J, v, surface(e.x, e.y, J.p.y));
        player_.position = P.eye - (player_.eye_position() - player_.position);
        player_.velocity = glm::vec3(0.0f);
        player_.yaw = P.yaw; player_.pitch = P.pitch;
        globe_moved_player_ = true;                    // (VIBE_TEST_HOLD holds this place now)
        road_joins::patches(J, s.corners);
        s.grid.resize(size_t(road_joins::kProfNU * road_joins::kProfNV));
        for (int iu = 0; iu < road_joins::kProfNU; ++iu)
            for (int iv = 0; iv < road_joins::kProfNV; ++iv) {
                const glm::vec2 q = road_joins::profile_xz(J, iu, iv);
                s.grid[size_t(iu * road_joins::kProfNV + iv)] = glm::vec3(q.x, surface(q.x, q.y, J.p.y), q.y);
            }
        for (glm::vec3& c : s.corners) c.y = surface(c.x, c.z, J.p.y);
        // (the lamp stands ON the seam's line, 6 m from its middle, and shines along it: the two patches are lit alike)
        const glm::vec2 st(-J.n.y, J.n.x), lamp(J.p.x - st.x * 6.0f, J.p.z - st.y * 6.0f);
        s.beam_pos = glm::vec4(lamp.x, surface(lamp.x, lamp.y, J.p.y) + 0.65f, lamp.y, 270.0f);
        s.beam_dir = glm::vec4(glm::normalize(glm::vec3(st.x, -0.030f, st.y)), std::cos(glm::radians(40.0f)));
        s.moved = true; s.wait = 0; s.since = now_s();
        return;
    }
    ++s.wait;
    if (s.asked) return;
    // (a new place: its models, the ground's baked texture and the shadows have to arrive - frames AND seconds)
    const bool ready = s.vi == 0 ? (s.wait > 420 && now_s() - s.since > 5.0) : s.wait > 150;
    if (ready && pending_screenshot_path_.empty()) {
        s.path = "build/trshot/" + s.prefix + "_" + J.name + "_" + s.light + "_" + road_joins::view_name(v) + ".png";
        s.sun_elev = env_->sun_elev;
        pending_screenshot_path_ = s.path;
        s.asked = true;
    }
}

}  // namespace vibe
