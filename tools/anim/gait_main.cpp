// vibe_animgait: is the player's gait upright? (2026-12-12, agent "gait"; the owner: "the animations of our player are drunk
// ... our pose is too crumbled"). Measures, without the game, the body's posture in numbers a viewer judges a gait by -
// trunk lean, the chest's lean, the head carried in front, the knees' bend under the body, the hips' height - and puts the
// LaFAN1 capture next to what we make of it:
//
//   vibe_animgait retarget <lafan1.zip> <base.qanim> [take ...]
//       each take raw (the capture's own skeleton) against its retarget on our skeleton, frame by frame, by pace
//   vibe_animgait player <asset.qanim> [<lafan1.zip> <out_prefix>]
//       the real controller (CharacterAnimator) held on one input (idle, walk, run, strafe, aimed walk ...): the same numbers,
//       which clips it plays; with a zip and a prefix also <prefix>_<case>.png - stick figures, side and front, the capture's
//       frame of the clip playing (grey, scaled to our legs) beside ours (blue / red)
//   vibe_animgait motion <asset.qanim> [--out=<prefix>] [--strafe] [--pace [--nosync]] [--nopush] [--tune.<x>=<v>] [--mp.<param>=<v>] [scenario ...]
//       the motion harness (anim/gait_harness.h, 2026-12-12 "gait2"): walk, run, sprint, starts and stops, turns, strafes, the
//       aimed walk, a slope - the real controller fed as the game feeds it; foot slide, hips sway, matcher switches and mirror
//       flips, pops, MotionBricks' share; with a prefix a 12-frame strip of each scenario's worst second
//
// LaFAN1 is CC BY-NC-ND 4.0: nothing here writes retargeted data, only numbers and pictures of this machine's run.
#include "anim/character_animator.h"
#include "anim/gait_harness.h"
#include "anim/gait_metrics.h"
#include "anim/offline/bvh.h"
#include "anim/offline/lafan.h"
#include "anim/offline/raw_clip.h"
#include "anim/offline/retarget.h"
#include "game/player.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

using namespace vibe;
using namespace vibe::anim::offline;
using vibe::anim::SkeletonDef;

namespace {

constexpr float kDeg = 57.29578f;

// The posture of one pose from joint positions (y up, any scale, any facing).
struct Posture {
    float trunk = 0;     // hips -> neck, degrees forward of vertical
    float chest = 0;     // chest (Spine2) -> neck, degrees forward of vertical
    float head = 0;      // neck -> head, degrees forward of vertical
    float knee = 0;      // the straighter knee's bend (the leg under the body), degrees
    float hips = 0;      // hips over the lower ankle / (thigh + shin)
    float shoulders = 0; // the shoulder joints' middle in front of the neck base, share of the trunk length
};
struct Joints { int hips, spine2, neck, head, lul, rul, ll, rl, lf, rf, la, ra; };

template <typename Find>
bool joints_of(Find find, Joints& j) {
    j = { find("Hips"), find("Spine2"), find("Neck"), find("Head"), find("LeftUpLeg"), find("RightUpLeg"), find("LeftLeg"), find("RightLeg"),
          find("LeftFoot"), find("RightFoot"), find("LeftArm"), find("RightArm") };
    for (int v : { j.hips, j.spine2, j.neck, j.head, j.lul, j.rul, j.ll, j.rl, j.lf, j.rf, j.la, j.ra }) if (v < 0) return false;
    return true;
}

template <typename P>
Posture posture(const Joints& j, P pos) {
    Posture o;
    glm::vec3 left = pos(j.lul) - pos(j.rul);
    left.y = 0.0f;
    left = glm::length(left) > 1e-6f ? glm::normalize(left) : glm::vec3(-1, 0, 0);
    const glm::vec3 up(0, 1, 0), fwd = glm::cross(left, up);
    auto lean = [&](glm::vec3 v) { return std::atan2(glm::dot(v, fwd), glm::dot(v, up)) * kDeg; };
    o.trunk = lean(pos(j.neck) - pos(j.hips));
    o.chest = lean(pos(j.neck) - pos(j.spine2));
    o.head = lean(pos(j.head) - pos(j.neck));
    auto bend = [&](int a, int b, int c) {
        const glm::vec3 u = glm::normalize(pos(b) - pos(a)), w = glm::normalize(pos(c) - pos(b));
        return std::acos(std::clamp(glm::dot(u, w), -1.0f, 1.0f)) * kDeg;
    };
    o.knee = std::min(bend(j.lul, j.ll, j.lf), bend(j.rul, j.rl, j.rf));
    const float leg = glm::length(pos(j.ll) - pos(j.lul)) + glm::length(pos(j.lf) - pos(j.ll));
    o.hips = (pos(j.hips).y - std::min(pos(j.lf).y, pos(j.rf).y)) / std::max(leg, 1e-6f);
    const float trunk_len = glm::length(pos(j.neck) - pos(j.hips));
    o.shoulders = glm::dot(0.5f * (pos(j.la) + pos(j.ra)) - pos(j.neck), fwd) / std::max(trunk_len, 1e-6f);
    return o;
}

struct Acc {
    double s[6] = {}; int n = 0;
    void add(const Posture& p) { s[0] += p.trunk; s[1] += p.chest; s[2] += p.head; s[3] += p.knee; s[4] += p.hips; s[5] += p.shoulders; ++n; }
    Posture mean() const { const double k = 1.0 / std::max(n, 1); return { float(s[0] * k), float(s[1] * k), float(s[2] * k), float(s[3] * k), float(s[4] * k), float(s[5] * k) }; }
};

void print_row(const char* a, const char* b, const char* c, const Posture& p, int n) {
    std::printf("| %s | %s | %s | %d | %.1f | %.1f | %.1f | %.1f | %.3f | %.3f |\n", a, b, c, n, double(p.trunk), double(p.chest), double(p.head), double(p.knee), double(p.hips), double(p.shoulders));
}
const char* kHead = "| take / case | pace | pose | frames | trunk deg | chest deg | head deg | knee deg | hips / leg | shoulders fwd / trunk |\n|---|---|---|---:|---:|---:|---:|---:|---:|---:|\n";

bool read_take(const std::string& zip, const std::string& file, Bvh& b) {
    std::string text, why;
    if (!zip_read_file(zip, file, text, &why) || !parse_bvh(text, b, &why)) { std::fprintf(stderr, "%s: %s\n", file.c_str(), why.c_str()); return false; }
    return true;
}

bool calibrated(const std::string& zip, const SkeletonDef& skel, RetargetParams& rp) {
    rp = lafan_params();
    Bvh cb;
    std::string why;
    if (!read_take(zip, lafan_calibration_take(), cb)) return false;
    if (!lafan_calibrate(cb, skel, rp, nullptr, &why)) { std::fprintf(stderr, "calibration: %s\n", why.c_str()); return false; }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
int retarget_main(int argc, char** argv) {
    const std::string zip = argv[2];
    anim::AnimAsset base;
    std::string why;
    if (!base.load(argv[3], &why)) { std::fprintf(stderr, "%s: %s\n", argv[3], why.c_str()); return 1; }
    const SkeletonDef& skel = base.skeleton;
    RetargetParams rp;
    if (!calibrated(zip, skel, rp)) return 1;
    std::vector<std::string> takes;
    for (int i = 4; i < argc; ++i) takes.push_back(argv[i]);
    if (takes.empty()) for (const LafanTake& t : lafan_takes()) takes.push_back(t.file);
    Joints jo;
    if (!joints_of([&](const char* n) { return skel.find(n); }, jo)) { std::fprintf(stderr, "our skeleton lacks a joint\n"); return 1; }
    {
        const Posture r = posture(jo, [&](int j) { return skel.rest_pos[size_t(j)]; });
        std::printf("%s", kHead);
        print_row("our rest pose", "-", "rest", r, 1);
    }
    for (const std::string& tk : takes) {
        Bvh b;
        if (!read_take(zip, tk, b)) continue;
        Joints jb;
        if (!joints_of([&](const char* n) { return b.find(n); }, jb)) { std::fprintf(stderr, "%s: joints\n", tk.c_str()); continue; }
        RawClip c, lim;
        if (!retarget_bvh(b, 0, b.frames, skel, rp, c, &why)) { std::fprintf(stderr, "%s: %s\n", tk.c_str(), why.c_str()); continue; }
        lim = c;
        limit_joints(skel, lim);
        const char* paces[] = { "standing", "walk 0.8-2", "run 2-4.5", "sprint 4.5+" };
        Acc raw[4], ret[4], lm[4];
        std::vector<float> knees;
        std::vector<glm::dmat3> G; std::vector<glm::dvec3> PB;
        std::vector<glm::quat> R; std::vector<glm::vec3> P;
        for (int f = 3; f + 3 < c.frames; ++f) {
            const glm::vec3 d = c.at(f + 3, 0).t - c.at(f - 3, 0).t;
            const float sp = std::sqrt(d.x * d.x + d.z * d.z) * c.info.sample_rate / 6.0f;
            const int k = sp < 0.15f ? 0 : sp < 0.8f ? -1 : sp < 2.0f ? 1 : sp < 4.5f ? 2 : 3;
            if (k < 0) continue;
            bvh_fk(b, f, G, PB);
            const Posture pr = posture(jb, [&](int j) { const glm::dvec3 v = PB[size_t(j)]; return glm::vec3(float(-v.x), float(v.y), float(-v.z)); });
            if (pr.hips < 0.80f) continue;      // (crouched / lying: cut out by the cook anyway)
            raw[k].add(pr);
            knees.push_back(pr.knee);
            clip_fk(skel, c, f, R, P);
            ret[k].add(posture(jo, [&](int j) { return P[size_t(j)]; }));
            clip_fk(skel, lim, f, R, P);
            lm[k].add(posture(jo, [&](int j) { return P[size_t(j)]; }));
        }
        if (!knees.empty()) { std::sort(knees.begin(), knees.end()); std::printf("    %s: the carrying knee in the capture, 1 / 5 / 50 %% of frames: %.1f / %.1f / %.1f deg\n", tk.c_str(), double(knees[knees.size() / 100]), double(knees[knees.size() / 20]), double(knees[knees.size() / 2])); }
        for (int k = 0; k < 4; ++k) {
            if (raw[k].n < 10) continue;
            print_row(tk.c_str(), paces[k], "capture", raw[k].mean(), raw[k].n);
            print_row(tk.c_str(), paces[k], "retarget", ret[k].mean(), ret[k].n);
            print_row(tk.c_str(), paces[k], "+ joint limits", lm[k].mean(), lm[k].n);
        }
        std::fflush(stdout);
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Stick figures.
struct Canvas {
    int W, H; std::vector<uint8_t> px;
    Canvas(int w, int h) : W(w), H(h), px(size_t(w) * size_t(h) * 3, 0) { for (size_t i = 0; i < px.size(); i += 3) { px[i] = 246; px[i + 1] = 244; px[i + 2] = 238; } }
    void put(int x, int y, const uint8_t* c) { if (x < 0 || y < 0 || x >= W || y >= H) return; uint8_t* p = &px[(size_t(y) * size_t(W) + size_t(x)) * 3]; p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; }
    void line(float x0, float y0, float x1, float y1, const uint8_t* c, int th) {
        const int n = int(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
        for (int i = 0; i <= n; ++i) {
            const float t = float(i) / float(n);
            const int x = int(x0 + (x1 - x0) * t), y = int(y0 + (y1 - y0) * t);
            for (int a = -th; a <= th; ++a) for (int b = -th; b <= th; ++b) put(x + a, y + b, c);
        }
    }
};
const uint8_t kL[3] = { 40, 90, 200 }, kR[3] = { 200, 50, 40 }, kC[3] = { 40, 40, 40 }, kGrey[3] = { 150, 150, 150 }, kFloor[3] = { 120, 110, 90 }, kVert[3] = { 215, 210, 200 };

// One figure in a panel: positions already in the figure's own frame (x right, y up, -z forward), metres, feet on y 0.
void figure(Canvas& cv, int px0, int py0, int pw, int ph, const std::vector<glm::vec3>& P, const std::vector<int>& parent, const std::vector<int>& side,
            const std::vector<char>& skip, bool grey) {
    const float scale = 150.0f;
    for (int view = 0; view < 2; ++view) {
        const float ox = float(px0 + pw / 4 + view * pw / 2), oy = float(py0 + ph - 20);
        if (!grey) { cv.line(ox - 70, oy, ox + 70, oy, kFloor, 0); cv.line(ox, oy, ox, oy - 2.0f * scale, kVert, 0); }
        auto X = [&](const glm::vec3& p) { return ox + (view == 0 ? p.z : -p.x) * scale; };     // side: forward to the left; front: his right on the left
        auto Y = [&](const glm::vec3& p) { return oy - p.y * scale; };
        for (size_t j = 0; j < P.size(); ++j) {
            const int pa = parent[j];
            if (pa < 0 || skip[j] || skip[size_t(pa)]) continue;
            const uint8_t* col = grey ? kGrey : side[j] == 0 ? kL : side[j] == 1 ? kR : kC;
            cv.line(X(P[size_t(pa)]), Y(P[size_t(pa)]), X(P[j]), Y(P[j]), col, grey ? 1 : 1);
        }
    }
}

// The figure's own frame: the hips' ground point at 0, the facing (from the hip line) along -z, the feet's lowest at 0.
std::vector<glm::vec3> normalised(std::vector<glm::vec3> P, int lul, int rul, int hips, float scale) {
    glm::vec3 left = P[size_t(lul)] - P[size_t(rul)];
    left.y = 0;
    left = glm::normalize(left);
    const glm::vec3 fwd = glm::cross(left, glm::vec3(0, 1, 0));
    const glm::vec3 o(P[size_t(hips)].x, 0, P[size_t(hips)].z);
    float low = 1e9f;
    for (auto& p : P) {
        const glm::vec3 d = p - o;
        p = glm::vec3(-glm::dot(d, left), d.y, -glm::dot(d, fwd)) * scale;
        low = std::min(low, p.y);
    }
    for (auto& p : P) p.y -= low;
    return P;
}

std::vector<int> sides(const std::vector<std::string>& names) {
    std::vector<int> s;
    for (const auto& n : names) s.push_back(n.rfind("Left", 0) == 0 ? 0 : n.rfind("Right", 0) == 0 ? 1 : 2);
    return s;
}

// ---------------------------------------------------------------------------------------------------------------------
int player_main(int argc, char** argv) {
    anim::AnimationSet set;
    std::string why;
    if (!set.load(argv[2], &why)) { std::fprintf(stderr, "%s: %s\n", argv[2], why.c_str()); return 1; }
    const char* zip = argc > 4 ? argv[3] : nullptr;
    const char* prefix = argc > 4 ? argv[4] : nullptr;
    const anim::IAnimationRuntime& rt = *set.runtime;
    const auto& sk = rt.skeleton();
    Joints jo;
    if (!joints_of([&](const char* n) { return sk.find(n); }, jo)) { std::fprintf(stderr, "skeleton lacks a joint\n"); return 1; }
    std::vector<char> skip(size_t(sk.size()), 0);
    for (int j = 0; j < sk.size(); ++j)
        for (const char* s : { "Index", "Middle", "Ring", "Pinky", "Thumb", "Lid", "Eye", "Brow", "Jaw", "Tongue", "Teeth" })
            if (sk.names[size_t(j)].find(s) != std::string::npos) skip[size_t(j)] = 1;
    struct Case { const char* name; float ax, ay; bool sprint, aiming; };
    const Case cases[] = {
        { "idle", 0, 0, false, false }, { "walk", 0, 0.4f, false, false }, { "run", 0, 1, false, false }, { "sprint", 0, 1, true, false },
        { "strafe", 1, 0, false, false }, { "backpedal", 0, -1, false, false }, { "aimed_walk", 0, 1, false, true }, { "aimed_strafe", 1, 0, false, true }, { "aimed_back", 0, -1, false, true },
    };
    std::printf("%s", kHead);
    const float dt = 1.0f / 60.0f;
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    std::map<std::string, Bvh> takes;
    for (const Case& c : cases) {
        game::Player p;
        p.position = glm::vec3(0.0f, 0.9f, 0.0f);
        p.on_ground = true;
        anim::CharacterAnimator an(set);
        {   // the third-person weapon style (tps.cpp tps_weapon_style), as vibe_animbench posture
            anim::WeaponDef& w = an.weapon;
            w.ready_shift = glm::vec3(0.02f, -0.25f, 0.09f); w.ready_pitch = -0.52f; w.ready_yaw = 0.22f;
            w.hip_fire_hold = 0.4f; w.recoil_duration = 0.12f; w.eye_relief = 0.09f;
        }
        game::PlayerInput pin{};
        pin.ax = c.ax; pin.ay = c.ay; pin.sprint = c.sprint; pin.aiming = c.aiming;
        Acc acc;
        std::map<std::string, int> clips;
        uint32_t sw0 = 0; int flips = 0; bool was_m = false; std::vector<float> sway;
        anim::gait::Report gr;          // (2026-12-12, agent "locodata": the animation lab's definitions, anim/gait_metrics.h)
        std::vector<std::vector<glm::vec3>> shots;
        std::vector<std::string> shot_src;
        std::vector<std::vector<glm::vec3>> shot_raw;
        std::vector<int> raw_parent;
        std::vector<std::string> raw_names;
        double speed = 0.0;
        for (float t = 0.0f; t < 9.0f; t += dt) {
            game::update_player(p, pin, world, dt * 0.5f);
            game::update_player(p, pin, world, dt * 0.5f);
            anim::CharacterAnimationInput in;
            in.dt = dt;
            in.position = p.position - glm::vec3(0.0f, 0.9f, 0.0f);
            in.velocity = p.velocity;
            const glm::vec2 mv = pin.move_axis();
            const glm::vec3 wish(mv.x, 0.0f, -mv.y);
            if (glm::dot(wish, wish) > 1e-6f) in.desired_velocity = wish * game::kPlayerMove.max_walk_speed * game::pace_mult(c.sprint, false, c.aiming);
            in.facing_yaw = 0.0f;
            in.grounded = p.on_ground;
            in.crouch = p.crouch_factor;
            in.eye_local = glm::vec3(0.0f, 0.9f + p.eye_offset_y(), -0.11f) / game::Player::kBodyScale;
            in.stand_eye_height = game::Player::kBodyEyeHeight;
            in.first_person = false;
            in.sight_aim = true;
            in.aiming = c.aiming;
            in.has_aim_point = true;
            in.aim_point = in.eye_local + glm::vec3(0.0f, 0.0f, -30.0f);
            an.update(in);
            if (t < 3.0f) continue;
            const auto m = an.model();
            std::vector<glm::vec3> P(m.size());
            for (size_t j = 0; j < m.size(); ++j) P[j] = glm::vec3(m[j][3]);
            acc.add(posture(jo, [&](int j) { return P[size_t(j)]; }));
            speed += glm::length(glm::vec2(p.velocity.x, p.velocity.z));
            const anim::AnimDebug& g = an.debug();
            const std::string cn = g.clip >= 0 ? rt.clip(g.clip).name : std::string("-");
            ++clips[cn];
            if (sw0 == 0) sw0 = g.switches + 1;
            if (acc.n > 1 && g.mirrored != was_m) ++flips;
            was_m = g.mirrored;
            sway.push_back(P[size_t(jo.hips)].x * 100.0f);
            for (int k = 0; k < 2; ++k) gr.slide.add(k, in.position + P[size_t(k ? jo.rf : jo.lf)] * game::Player::kBodyScale, 0.0f, g.contact[k], dt);
            gr.hips.add(P[size_t(jo.hips)].x);
            gr.switches.add_count(g.switches, dt);
            gr.flips.add_flag(g.mirrored, dt);
            // three moments a case for the picture
            const int fi = int(std::lround((t - 3.0f) / dt));
            if (prefix && (fi == 30 || fi == 120 || fi == 250)) {
                shots.push_back(normalised(P, jo.lul, jo.rul, jo.hips, 1.0f));
                std::string src = cn;
                std::vector<glm::vec3> raw;
                // the capture's frame of the clip playing: its provenance "LaFAN1 lafan1.zip/<file> frames A..B"
                const std::string& prov = g.clip >= 0 ? set.runtime->clip(g.clip).provenance : std::string();
                const size_t zp = prov.find("lafan1.zip/"), fp = prov.find(" frames ");
                if (zip && zp != std::string::npos && fp != std::string::npos) {
                    const std::string file = prov.substr(zp + 11, fp - zp - 11);
                    const int a = std::atoi(prov.c_str() + fp + 8);
                    if (!takes.count(file)) { Bvh b; if (read_take(zip, file, b)) takes[file] = std::move(b); }
                    if (takes.count(file)) {
                        const Bvh& b = takes[file];
                        const int f = std::clamp(a - b.calibration_dropped + int(std::lround(g.clip_time * 30.0f)), 0, b.frames - 1);
                        std::vector<glm::dmat3> G; std::vector<glm::dvec3> PB;
                        bvh_fk(b, f, G, PB);
                        raw.resize(PB.size());
                        for (size_t j = 0; j < PB.size(); ++j) raw[j] = glm::vec3(float(-PB[j].x), float(PB[j].y), float(-PB[j].z));
                        Joints jb;
                        joints_of([&](const char* n) { return b.find(n); }, jb);
                        const float leg_b = glm::length(raw[size_t(jb.ll)] - raw[size_t(jb.lul)]) + glm::length(raw[size_t(jb.lf)] - raw[size_t(jb.ll)]);
                        const float leg_o = glm::length(sk.rest_pos[size_t(jo.ll)] - sk.rest_pos[size_t(jo.lul)]) + glm::length(sk.rest_pos[size_t(jo.lf)] - sk.rest_pos[size_t(jo.ll)]);
                        raw = normalised(raw, jb.lul, jb.rul, jb.hips, leg_o / leg_b);
                        raw_parent.clear(); raw_names.clear();
                        for (const auto& bj : b.joints) { raw_parent.push_back(bj.parent); raw_names.push_back(bj.name); }
                        char w[160];
                        std::snprintf(w, sizeof w, "%s frame %d%s", file.c_str(), f, g.mirrored ? " (mirrored)" : "");
                        src += std::string(" = ") + w;
                    }
                }
                shot_src.push_back(src);
                shot_raw.push_back(raw);
            }
        }
        const Posture mp = acc.mean();
        char pace[32];
        std::snprintf(pace, sizeof pace, "%.2f m/s", speed / std::max(acc.n, 1));
        std::vector<std::pair<int, std::string>> top;
        for (auto& [k, v] : clips) top.push_back({ v, k });
        std::sort(top.rbegin(), top.rend());
        std::string tl;
        for (size_t i = 0; i < top.size() && i < 3; ++i) tl += (i ? ", " : "") + top[i].second + " " + std::to_string(100 * top[i].first / std::max(acc.n, 1)) + "%";
        print_row(c.name, pace, tl.c_str(), mp, acc.n);
        std::printf("    %s (gait_metrics): slide %.1f cm/s (worst %.1f, planted %.0f %%), hips rms %.2f cm p2p %.2f cm, switches %.2f /s, flips %.2f /s\n", c.name,
                    double(gr.slide.mean_cm_s()), double(gr.slide.worst), double(gr.slide.planted_pct()), double(gr.hips.rms_cm()), double(gr.hips.p2p_cm()),
                    double(gr.switches.per_s()), double(gr.flips.per_s()));
        std::sort(sway.begin(), sway.end());
        std::printf("    %s: clip switches %.2f /s, mirror flips %.2f /s, hips side to side %.1f cm (5 - 95 %%)\n", c.name, double(an.debug().switches - (sw0 - 1)) / (acc.n * dt), double(flips) / (acc.n * dt), double(sway[sway.size() * 95 / 100] - sway[sway.size() * 5 / 100]));
        if (prefix && !shots.empty()) {
            const int pw = 560, ph = 360;
            Canvas cv(pw * int(shots.size()), ph);
            std::vector<int> sp; for (int j = 0; j < sk.size(); ++j) sp.push_back(sk.parents[size_t(j)] == 0 ? -1 : sk.parents[size_t(j)]);
            const std::vector<int> sd = sides(sk.names);
            for (size_t i = 0; i < shots.size(); ++i) {
                if (!shot_raw[i].empty()) {
                    std::vector<int> rpar = raw_parent;
                    const std::vector<int> rs = sides(raw_names);
                    figure(cv, int(i) * pw, 0, pw, ph, shot_raw[i], rpar, rs, std::vector<char>(shot_raw[i].size(), 0), true);
                }
                figure(cv, int(i) * pw, 0, pw, ph, shots[i], sp, sd, skip, false);
                if (i) cv.line(float(int(i) * pw), 0.0f, float(int(i) * pw), float(ph - 1), kVert, 0);
                std::printf("    %s picture %zu: %s\n", c.name, i, shot_src[i].c_str());
            }
            const std::string out = std::string(prefix) + "_" + c.name + ".png";
            if (!stbi_write_png(out.c_str(), cv.W, cv.H, 3, cv.px.data(), cv.W * 3)) std::fprintf(stderr, "could not write %s\n", out.c_str());
        }
        std::fflush(stdout);
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Every clip whose name starts with `prefix`: its posture over its frames (mean and the 95th percentile of the trunk's
// lean), its pace and the hips' sway sideways - which pieces of the captures stand bent over or walk stylised.
int clips_main(int argc, char** argv) {
    anim::AnimationSet set;
    std::string why;
    if (!set.load(argv[2], &why)) { std::fprintf(stderr, "%s: %s\n", argv[2], why.c_str()); return 1; }
    const std::string prefix = argc > 3 ? argv[3] : "lafan_";
    const anim::IAnimationRuntime& rt = *set.runtime;
    const auto& sk = rt.skeleton();
    Joints jo;
    if (!joints_of([&](const char* n) { return sk.find(n); }, jo)) return 1;
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(size_t(sk.size()));
    std::vector<glm::mat4> model(size_t(sk.size()));
    // (2026-12-12, agent "locodata") + the STANCE SLIDE: per frame the slower ankle's ground speed (the foot that stands, if
    // any does), its mean over the clip's moving frames (root over 0.5 m/s), cm/s - the slide the capture itself has, before
    // the game's foot locking hides it; and the summary per kind of clip at the end (the prefix up to its second '_').
    struct Row { float trunk, trunk95, knee, speed, dur, slide; std::string name; uint32_t tags; };
    std::vector<Row> rows;
    const int lfo = sk.find("LeftFoot"), rfo = sk.find("RightFoot");
    for (int id = 0; id < rt.num_clips(); ++id) {
        const anim::ClipInfo& ci = rt.clip(id);
        if (ci.name.rfind(prefix, 0) != 0) continue;
        std::vector<float> tr;
        Acc acc;
        glm::vec3 first{}, last{}, pl{}, pr{}, proot{};
        double slide = 0.0; int sn = 0; bool have = false;
        const float dtc = 1.0f / 30.0f;
        for (float t = 0.0f; t <= ci.duration; t += dtc) {
            rt.sample(*ctx, 0, id, t, local);
            rt.local_to_model(*ctx, local, model);
            const Posture p = posture(jo, [&](int j) { return glm::vec3(model[size_t(j)][3]); });
            acc.add(p);
            tr.push_back(p.trunk);
            if (t == 0.0f) first = local[0].t;
            last = local[0].t;
            const glm::vec3 l = glm::vec3(model[size_t(lfo)][3]), r = glm::vec3(model[size_t(rfo)][3]), ro = local[0].t;
            if (have) {
                auto gs = [&](glm::vec3 a, glm::vec3 b) { const glm::vec3 d = b - a; return std::sqrt(d.x * d.x + d.z * d.z) / dtc; };
                if (gs(proot, ro) > 0.5f) { slide += std::min(gs(pl, l), gs(pr, r)); ++sn; }
            }
            pl = l; pr = r; proot = ro; have = true;
        }
        std::sort(tr.begin(), tr.end());
        const Posture m = acc.mean();
        const glm::vec3 d = last - first;
        rows.push_back({ m.trunk, tr[tr.size() * 95 / 100], m.knee, std::sqrt(d.x * d.x + d.z * d.z) / std::max(ci.duration, 0.01f), ci.duration,
                         sn ? float(slide / sn * 100.0) : 0.0f, ci.name, ci.tags });
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.trunk95 > b.trunk95; });
    std::printf("| clip | tags | seconds | m/s (net) | trunk mean | trunk p95 | knee mean | stance slide cm/s |\n|---|---:|---:|---:|---:|---:|---:|---:|\n");
    for (const Row& r : rows) std::printf("| %s | %x | %.1f | %.2f | %.1f | %.1f | %.1f | %.1f |\n", r.name.c_str(), r.tags, double(r.dur), double(r.speed), double(r.trunk), double(r.trunk95), double(r.knee), double(r.slide));
    struct Sum { double s = 0, trunk = 0, t95 = 0, knee = 0, speed = 0, slide = 0; int n = 0; };
    std::map<std::string, Sum> kinds;
    for (const Row& r : rows) {
        const size_t a = r.name.find('_'), b = a == std::string::npos ? a : r.name.find('_', a + 1);
        Sum& k = kinds[r.name.substr(0, b)];
        const double w = r.dur;
        k.s += w; k.trunk += w * r.trunk; k.t95 = std::max(k.t95, double(r.trunk95)); k.knee += w * r.knee; k.speed += w * r.speed; k.slide += w * r.slide; ++k.n;
    }
    std::printf("\n| kind | clips | minutes | m/s | trunk mean | trunk p95 (worst clip) | knee mean | stance slide cm/s |\n|---|---:|---:|---:|---:|---:|---:|---:|\n");
    for (const auto& [k, v] : kinds)
        std::printf("| %s | %d | %.1f | %.2f | %.1f | %.1f | %.1f | %.1f |\n", k.c_str(), v.n, v.s / 60.0, v.speed / v.s, v.trunk / v.s, v.t95, v.knee / v.s, v.slide / v.s);
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// THE MOTION HARNESS (anim/gait_harness.h): every scenario through the real controller, the table of what reads as wonky,
// and with a prefix <prefix>_<scenario>.png - 12 frames over the scenario's worst second (the most matcher switches, then
// the largest pop), side view on top (forward to the left), seen from above below (forward up); a frame with a switch has
// a red bar over it, a mirrored one a black dot.
void strip(const std::string& out, const std::vector<anim::gait::Frame>& fr, const anim::SkeletonDef& sk) {
    if (fr.size() < 60) return;
    int best = 0;
    float score = -1.0f;
    for (size_t a = 0; a + 60 <= fr.size(); a += 6) {
        float s = 0.0f;
        for (size_t i = a; i < a + 60; ++i) s += fr[i].switched ? 1.0f : 0.0f;
        if (s > score) { score = s; best = int(a); }
    }
    const int cw = 150, ch = 300, th = 170, n = 12;
    Canvas cv(cw * n, ch + th);
    std::vector<char> skip(size_t(sk.size()), 0);
    for (int j = 0; j < sk.size(); ++j)
        for (const char* s : { "Index", "Middle", "Ring", "Pinky", "Thumb", "Lid", "Eye", "Brow", "Jaw", "Tongue", "Teeth" })
            if (sk.names[size_t(j)].find(s) != std::string::npos) skip[size_t(j)] = 1;
    const std::vector<int> sd = sides(sk.names);
    const uint8_t kRed[3] = { 220, 30, 30 };
    for (int c = 0; c < n; ++c) {
        const anim::gait::Frame& f = fr[size_t(best + c * 5)];
        bool sw = false;
        for (int i = best + c * 5 - 4; i <= best + c * 5; ++i) if (i >= 0 && fr[size_t(i)].switched) sw = true;
        const float ox = float(c * cw + cw / 2), oy = float(ch - 12), sc = 140.0f;
        cv.line(ox - 60, oy, ox + 60, oy, kFloor, 0);
        cv.line(ox, oy, ox, oy - 1.9f * sc, kVert, 0);
        const float tx = ox, ty = float(ch + th / 2), ts = 220.0f;
        cv.line(tx - 50, ty, tx + 50, ty, kVert, 0);
        cv.line(tx, ty - 60, tx, ty + 60, kVert, 0);
        for (int j = 1; j < sk.size(); ++j) {
            const int pa = sk.parents[size_t(j)];
            if (pa <= 0 || skip[size_t(j)]) continue;
            const glm::vec3 a = f.model[size_t(pa)], b = f.model[size_t(j)];
            const uint8_t* col = sd[size_t(j)] == 0 ? kL : sd[size_t(j)] == 1 ? kR : kC;
            cv.line(ox + a.z * sc, oy - a.y * sc, ox + b.z * sc, oy - b.y * sc, col, 1);
            cv.line(tx + a.x * ts, ty + a.z * ts, tx + b.x * ts, ty + b.z * ts, col, 0);
        }
        if (sw) cv.line(float(c * cw + 10), 6.0f, float(c * cw + cw - 10), 6.0f, kRed, 2);
        if (f.mirrored) cv.line(float(c * cw + 12), 18.0f, float(c * cw + 14), 18.0f, kC, 3);
        if (c) cv.line(float(c * cw), 0.0f, float(c * cw), float(ch + th - 1), kVert, 0);
    }
    if (!stbi_write_png(out.c_str(), cv.W, cv.H, 3, cv.px.data(), cv.W * 3)) std::fprintf(stderr, "could not write %s\n", out.c_str());
    else std::printf("    %s: frames %.2f - %.2f s\n", out.c_str(), double(best) / 60.0, double(best + 55) / 60.0);
}

int motion_main(int argc, char** argv) {
    anim::AnimationSet set;
    std::string why;
    if (!set.load(argv[2], &why)) { std::fprintf(stderr, "%s: %s\n", argv[2], why.c_str()); return 1; }
    // options: --out=<prefix> (strips), --strafe (the body on the view: third_person_strafe), --pace (the human pace / soft
    // sync), --nopush (the prediction without the slow-pace push), --halflife=<s>, then scenario names (none: all)
    const char* prefix = nullptr;
    anim::gait::Options opt;
    anim::MatcherParams mp;
    bool own_mp = false;
    std::vector<std::string> only;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a.rfind("--out=", 0) == 0) prefix = argv[i] + 6;
        else if (a == "--strafe") opt.face_travel = false;
        else if (a == "--pace") opt.pace = true;
        else if (a == "--nosync") opt.pace_sync = false;
        else if (a.rfind("--pace_start=", 0) == 0) opt.pace_params.start_time = float(std::atof(argv[i] + 13));
        else if (a.rfind("--pace_stop=", 0) == 0) opt.pace_params.stop_time = float(std::atof(argv[i] + 12));
        else if (a.rfind("--max_offset=", 0) == 0) opt.pace_params.max_offset = float(std::atof(argv[i] + 13));
        else if (a == "--nopush") opt.slow_push = false;
        else if (a.rfind("--halflife=", 0) == 0) opt.inertial_halflife = float(std::atof(argv[i] + 11));
        else if (a.rfind("--tune.", 0) == 0) {
            const size_t eq = a.find('=');
            opt.tune.push_back({ a.substr(7, eq - 7), float(std::atof(a.c_str() + eq + 1)) });
        } else if (a.rfind("--mp.", 0) == 0) {      // --mp.<field>=<value>: a matcher parameter
            own_mp = true;
            const size_t eq = a.find('=');
            const std::string k = a.substr(5, eq - 5);
            const float v = float(std::atof(a.c_str() + eq + 1));
            if (k == "min_switch_interval") mp.min_switch_interval = v;
            else if (k == "keep_ratio") mp.keep_ratio = v;
            else if (k == "steady_keep_ratio") mp.steady_keep_ratio = v;
            else if (k == "search_interval") mp.search_interval = v;
            else if (k == "steady_max_speed") mp.steady_max_speed = v;
            else std::fprintf(stderr, "unknown matcher parameter %s\n", k.c_str());
        } else only.push_back(a);
    }
    if (own_mp) opt.matcher = &mp;
    std::printf("| scenario | m/s | slide cm/s (worst) | hips rms / p2p cm | switches /s | flips /s | pop cm | turn pop deg (p99) | knee deg | MotionBricks %% | top clip |\n"
                "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|\n");
    for (const anim::gait::Scenario& sc : anim::gait::scenarios()) {
        if (!only.empty() && std::find(only.begin(), only.end(), sc.name) == only.end()) continue;
        std::vector<anim::gait::Frame> fr;
        const anim::gait::Metrics m = anim::gait::run(set, sc, prefix ? &fr : nullptr, opt);
        std::printf("| %s | %.2f | %.1f (%.0f) | %.1f / %.1f | %.2f | %.2f | %.1f | %.1f (%.1f) | %.1f | %.0f | %s |\n", sc.name.c_str(), double(m.speed), double(m.slide),
                    double(m.slide_worst), double(m.hip_rms), double(m.hip_p2p), double(m.switches_ps), double(m.flips_ps), double(m.pop_cm), double(m.turn_pop),
                    double(m.turn_pop_p99), double(m.knee_deg), double(m.mbricks), m.top_clip.c_str());
        std::printf("    (pop: %s; largest turn pop: %s at %.2f s)\n", m.pop_joint.c_str(), m.turn_pop_joint.c_str(), double(m.turn_pop_time));
        std::fflush(stdout);
        if (prefix) strip(std::string(prefix) + "_" + sc.name + ".png", fr, set.runtime->skeleton());
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 2 && !std::strcmp(argv[1], "motion")) return motion_main(argc, argv);
    if (argc > 2 && !std::strcmp(argv[1], "clips")) return clips_main(argc, argv);
    if (argc > 3 && !std::strcmp(argv[1], "retarget")) return retarget_main(argc, argv);
    if (argc > 2 && !std::strcmp(argv[1], "player")) return player_main(argc, argv);
    std::fprintf(stderr, "usage: vibe_animgait retarget <lafan1.zip> <base.qanim> [take ...]\n       vibe_animgait player <asset.qanim> [<lafan1.zip> <out_prefix>]\n       vibe_animgait motion <asset.qanim> [--out=<prefix>] [--strafe] [--pace [--nosync]] [--nopush] [--tune.<x>=<v>] [--mp.<param>=<v>] [scenario ...]\n");
    return 2;
}
