#include "anim/offline/lafan.h"

#include "anim/motion_db.h"
#include "anim/offline/motion_build.h"
#include "anim/runtime.h"

#include <glm/gtc/quaternion.hpp>
#include <miniz.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>

namespace vibe::anim::offline {

namespace {

double secs_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

const char* kLicence = "CC BY-NC-ND 4.0 - LaFAN1 dataset (Ubisoft La Forge); adapted locally on this machine, never distributed";

// The short name of a take: "walk1_subject1.bvh" -> "walk1_s1".
std::string short_name(const std::string& file) {
    std::string s = file.substr(0, file.rfind('.'));
    const size_t k = s.find("_subject");
    if (k != std::string::npos) s = s.substr(0, k) + "_s" + s.substr(k + 8);
    return s;
}

// The joint's world rotation relative to its parent's (file axes).
glm::dmat3 local_of(const std::vector<glm::dmat3>& G, const Bvh& b, int j) {
    const int p = b.joints[size_t(j)].parent;
    return p < 0 ? G[size_t(j)] : glm::transpose(G[size_t(p)]) * G[size_t(j)];
}

glm::dvec3 axis_angle(const glm::dmat3& m) {
    const glm::dquat q = glm::normalize(glm::quat_cast(m));
    const double s = std::sqrt(std::max(0.0, 1.0 - q.w * q.w));
    const double a = 2.0 * std::acos(std::clamp(q.w, -1.0, 1.0));
    if (s < 1e-9) return glm::dvec3(0.0);
    const glm::dvec3 ax = glm::dvec3(q.x, q.y, q.z) / s;
    return ax * (a > glm::pi<double>() ? a - 2.0 * glm::pi<double>() : a);
}

// One piece of a take: frames [a, b), what it is.
struct Span { int a, b; int kind; };     // kind 1 standing still, 2 moving

// Cuts a retargeted take into standing-still and moving pieces; frames where the hips are low (crouched, sitting,
// lying, getting up) are left out with a margin. Short pieces join their neighbour.
std::vector<Span> cut_take(const SkeletonDef& skel, const RawClip& c) {
    const int n = c.frames, hips = skel.find("Hips");
    const float rate = c.info.sample_rate;
    const float stand_h = skel.rest_pos[size_t(hips)].y;
    std::vector<float> speed(static_cast<size_t>(n)), yawr(static_cast<size_t>(n)), hy(static_cast<size_t>(n));
    for (int f = 0; f < n; ++f) {
        const int a = std::max(f - 3, 0), b = std::min(f + 3, n - 1);
        const glm::vec3 d = c.at(b, 0).t - c.at(a, 0).t;
        speed[size_t(f)] = std::sqrt(d.x * d.x + d.z * d.z) * rate / float(std::max(b - a, 1));
        const glm::vec3 fa = c.at(a, 0).r * glm::vec3(0, 0, -1), fb = c.at(b, 0).r * glm::vec3(0, 0, -1);
        yawr[size_t(f)] = std::abs(wrap_angle(std::atan2(fb.x, -fb.z) - std::atan2(fa.x, -fa.z))) * rate / float(std::max(b - a, 1));
        hy[size_t(f)] = c.at(f, hips).t.y;      // (the root is on the ground: the hips' height over it)
    }
    std::vector<int> k(static_cast<size_t>(n));
    for (int f = 0; f < n; ++f) k[size_t(f)] = hy[size_t(f)] < 0.80f * stand_h ? 0 : (speed[size_t(f)] < 0.18f && yawr[size_t(f)] < 0.6f) ? 1 : 2;
    // bent over (getting the breath back, looking at the floor) or walking hunched: out as the low frames (lafan_upright)
    {
        std::vector<glm::quat> rot;
        std::vector<glm::vec3> pos;
        for (int f = 0; f < n; ++f) {
            if (k[size_t(f)] == 0) continue;
            clip_fk(skel, c, f, rot, pos);
            if (!lafan_upright(frame_posture(skel, pos), speed[size_t(f)])) k[size_t(f)] = 0;
        }
    }
    // low frames: dropped with 0.3 s round them
    {
        std::vector<int> k2 = k;
        const int m = int(0.3f * rate);
        for (int f = 0; f < n; ++f)
            if (k[size_t(f)] == 0)
                for (int g = std::max(f - m, 0); g <= std::min(f + m, n - 1); ++g) k2[size_t(g)] = 0;
        k = k2;
    }
    auto runs = [&]() {
        std::vector<Span> r;
        for (int f = 0; f < n;) {
            int e = f;
            while (e < n && k[size_t(e)] == k[size_t(f)]) ++e;
            r.push_back({ f, e, k[size_t(f)] });
            f = e;
        }
        return r;
    };
    // standing still shorter than 0.8 s is a moment of a walk; moving shorter than 0.4 s between two stands is a shuffle of the stand
    for (const Span& s : runs())
        if (s.kind == 1 && s.b - s.a < int(0.8f * rate)) for (int f = s.a; f < s.b; ++f) k[size_t(f)] = 2;
    {
        const std::vector<Span> r = runs();
        for (size_t i = 1; i + 1 < r.size(); ++i)
            if (r[i].kind == 2 && r[i - 1].kind == 1 && r[i + 1].kind == 1 && r[i].b - r[i].a < int(0.4f * rate))
                for (int f = r[i].a; f < r[i].b; ++f) k[size_t(f)] = 1;
    }
    std::vector<Span> out;
    for (const Span& s : runs())
        if (s.kind != 0 && s.b - s.a >= int(0.7f * rate)) out.push_back(s);
    return out;
}

// THE AIM AT REST (2026-12-11, the owner: "use LaFAN1's aim posture as the base for holding / aiming the gun - the shoulder
// from real data"): the longest stretch of an aimed take where the performer stands still with both hands up in front of
// the chest, a little apart (a rifle at the shoulder), as a clip of up to 2.5 s - lafan_aim_stand, an action clip the
// animator's aim layer takes the upper body from (character_animator.cpp aim_data_layer). Frames [a, b); a == b: none.
std::pair<int, int> aim_stand_span(const SkeletonDef& skel, const RawClip& c) {
    const int n = c.frames;
    const float rate = c.info.sample_rate;
    const int lh = skel.find("LeftHand"), rh = skel.find("RightHand"), ch = skel.find("Spine2"), hd = skel.find("Head");
    if (lh < 0 || rh < 0 || ch < 0 || hd < 0) return { 0, 0 };
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    std::vector<char> ok(size_t(n), 0);
    for (int f = 0; f < n; ++f) {
        const int a = std::max(f - 3, 0), b = std::min(f + 3, n - 1);
        const glm::vec3 d = c.at(b, 0).t - c.at(a, 0).t;
        const float speed = std::sqrt(d.x * d.x + d.z * d.z) * rate / float(std::max(b - a, 1));
        if (speed > 0.15f) continue;
        clip_fk(skel, c, f, rot, pos);
        const glm::quat inv = glm::inverse(rot[0]);
        auto L = [&](int j) { return inv * (pos[size_t(j)] - pos[0]); };          // root frame: x right, -z forward
        const glm::vec3 pl = L(lh), pr = L(rh), pc = L(ch), ph = L(hd);
        const float apart = glm::length(pl - pr);
        const bool up = pl.y > pc.y - 0.05f && pr.y > pc.y - 0.10f && pl.y < ph.y + 0.10f && pr.y < ph.y + 0.10f;
        const bool front = -(pl.z - pc.z) > 0.25f;                                    // the support hand well out in front
        ok[size_t(f)] = up && front && apart > 0.18f && apart < 0.65f;
    }
    int best_a = 0, best_n = 0;
    for (int f = 0; f < n;) {
        if (!ok[size_t(f)]) { ++f; continue; }
        int e = f;
        while (e < n && ok[size_t(e)]) ++e;
        if (e - f > best_n) { best_n = e - f; best_a = f; }
        f = e;
    }
    if (best_n < int(0.8f * rate)) return { 0, 0 };
    const int len = std::min(best_n, int(2.5f * rate));
    const int a = best_a + (best_n - len) / 2;
    return { a, a + len };
}

void finish_clip(const SkeletonDef& skel, RawClip& clip, const CompressParams& cp) {
    if (cp.limit_joints) { spread_pops(skel, clip); limit_joints(skel, clip); }
    relabel_contacts_strict(skel, clip);
}

}  // namespace

std::vector<LafanTake> lafan_takes() {
    const uint32_t loco = kTagLocomotion, jump = kTagJump, armed = kTagLocomotion | kTagArmed;
    // (one or two performers of each script: the five did the same script, and every take is four minutes)
    return {
        { "walk1_subject1.bvh", loco }, { "walk1_subject5.bvh", loco },     // walking every way, starts, stops, turns
        { "walk2_subject1.bvh", loco }, { "walk2_subject3.bvh", loco },
        // (2026-12-12, agent "gait": NOT walk3 nor walk4 - the performers walk in a style of their own there, measured on the
        //  retarget at a walk: walk4 s1 the trunk 52 degrees forward, walk3 s5 51, walk3 s2 / s4 the head bowed 36 - 39
        //  against 21 - 27 in walk1; the piece walk3_s4_p09 was 100 % of the player's plain walk - rounded back, head down,
        //  feet crossing in line. Nor walk2 s4: trunk 17, head 49.)
        { "run1_subject2.bvh", loco },  { "run2_subject1.bvh", loco },      // jogging and running, back-pedals, cuts
        { "sprint1_subject2.bvh", loco }, { "sprint1_subject4.bvh", loco },
        { "jumps1_subject1.bvh", jump }, { "jumps1_subject2.bvh", jump },   // take-off, flight, landing
        { "aiming1_subject1.bvh", armed }, { "aiming2_subject2.bvh", armed },   // walking with a rifle up, every way
    };
}

const char* lafan_calibration_take() { return "walk1_subject1.bvh"; }

FramePosture frame_posture(const SkeletonDef& s, const std::vector<glm::vec3>& p) {
    FramePosture o;
    const int hips = s.find("Hips"), neck = s.find("Neck"), lu = s.find("LeftUpLeg"), ru = s.find("RightUpLeg"), ll = s.find("LeftLeg"),
              rl = s.find("RightLeg"), lf = s.find("LeftFoot"), rf = s.find("RightFoot");
    if (hips < 0 || neck < 0 || lu < 0 || ru < 0 || ll < 0 || rl < 0 || lf < 0 || rf < 0 || p.size() < size_t(s.size())) return o;
    glm::vec3 left = p[size_t(lu)] - p[size_t(ru)];
    left.y = 0.0f;
    if (glm::length(left) < 1e-6f) return o;
    left = glm::normalize(left);
    const glm::vec3 fwd = glm::cross(left, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 t = p[size_t(neck)] - p[size_t(hips)];
    o.trunk = glm::degrees(std::atan2(glm::dot(t, fwd), t.y));
    auto bend = [&](int a, int b, int c) {
        const glm::vec3 u = p[size_t(b)] - p[size_t(a)], w = p[size_t(c)] - p[size_t(b)];
        if (glm::length(u) < 1e-6f || glm::length(w) < 1e-6f) return 0.0f;
        return glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(u), glm::normalize(w)), -1.0f, 1.0f)));
    };
    o.knee = std::min(bend(lu, ll, lf), bend(ru, rl, rf));
    return o;
}

float lafan_max_trunk_lean(float speed) { return std::min(14.0f + 4.0f * std::max(speed, 0.0f), 34.0f); }

bool lafan_upright(const FramePosture& p, float speed) {
    if (p.trunk > lafan_max_trunk_lean(speed) || p.trunk < -12.0f) return false;
    if (speed < 0.5f && p.knee > 28.0f) return false;
    return true;
}

RetargetParams lafan_params() {
    RetargetParams p;
    p.axes = glm::dmat3(-1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, -1.0);   // (the facing is put right by the calibration)
    p.leg_upper = "LeftLeg";            // (its offset is the thigh, the foot's the shin)
    p.leg_lower = "LeftFoot";
    p.ground_percentile = 0.25f;        // (walks, runs and jumps in one take: a low share of the lower ankle's heights)
    p.contact = cmu_params().contact;
    // (2026-12-12, agent "gait") The capture's carrying knee never straightens: over four minutes of walk1 its straightest 1 % of
    // frames are still bent 9.6 - 10.2 degrees (aiming1 6.6, run1 13.6), standing 13 - 21 on average - a knee goes to 0 - 5 at
    // every step and standing. Played as captured the soldier walked and stood on bent knees, the hips 3 - 4 % of the leg low
    // (vibe_animgait). 8 degrees off every bend (half of a bend under 16).
    p.knee_unbend = 8.0f;
    // Every joint by its turn from the calibration pose ("" = no direction fix): the calibration already puts each
    // limb bone where ours is (lafan_calibrate).
    p.map = { { "Hips", "Hips", "", "" }, { "Spine", "Spine", "", "" }, { "Spine1", "Spine1", "", "" },
              { "Spine2", "Spine2", "", "" }, { "Neck", "Neck", "", "" }, { "Head", "Head", "", "" } };
    for (const char* S : { "Left", "Right" }) {
        const std::string s(S);
        for (const char* j : { "Shoulder", "Arm", "ForeArm", "Hand", "UpLeg", "Leg", "Foot" }) p.map.push_back({ s + j, s + j, "", "" });
        p.map.push_back({ s + "ToeBase", s + "Toe", "", "" });
    }
    return p;
}

bool lafan_calibrate(const Bvh& b, const SkeletonDef& skel, RetargetParams& p, LafanCalibration* rep, std::string* why) {
    auto fail = [&](const std::string& m) { if (why) *why = m; return false; };
    const glm::dmat3& C = p.axes;
    const glm::dmat3 Ct = glm::transpose(C);
    const int nj = int(b.joints.size());
    auto J = [&](const std::string& n) { return b.find(n); };
    for (const char* n : { "Hips", "LeftUpLeg", "RightUpLeg", "LeftLeg", "RightLeg", "LeftForeArm", "RightForeArm", "LeftFoot", "RightFoot", "LeftHand", "RightHand" })
        if (J(n) < 0) return fail(std::string("the capture has no joint ") + n);
    std::vector<glm::dmat3> G;
    std::vector<glm::dvec3> P;
    // The standing frame: within the first 10 s, the one where the hips move least (the take begins standing).
    int N = 0;
    {
        double best = 1e30;
        const int last = std::min(b.frames - 2, int(10.0 / b.frame_time));
        glm::dvec3 prev(0.0);
        for (int f = 0; f <= last; ++f) {
            bvh_fk(b, f, G, P);
            const glm::dvec3 h = P[size_t(J("Hips"))];
            if (f > 0) {
                const double v = glm::length(h - prev);
                if (v < best) { best = v; N = f; }
            }
            prev = h;
        }
    }
    // The hinges, from the capture's own bends: the mean turn (axis x angle) of the knee / the elbow against its parent.
    glm::dvec3 hinge[4] = {};      // L knee, R knee, L elbow, R elbow
    double total[4] = {};
    const int hj[4] = { J("LeftLeg"), J("RightLeg"), J("LeftForeArm"), J("RightForeArm") };
    for (int f = 0; f < b.frames; f += 3) {
        bvh_fk(b, f, G, P);
        for (int i = 0; i < 4; ++i) {
            const glm::dvec3 aa = axis_angle(local_of(G, b, hj[i]));
            hinge[i] += aa;
            total[i] += glm::length(aa);
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (glm::length(hinge[i]) < 1e-6) return fail("the capture's knees / elbows never bend");
        if (rep) (i < 2 ? rep->knee_axis_share[i] : rep->elbow_axis_share[i - 2]) = float(glm::length(hinge[i]) / std::max(total[i], 1e-9));
        hinge[i] = glm::normalize(hinge[i]);
    }
    bvh_fk(b, N, G, P);
    // The facing taken off: the hip line along the file's +x (the character's left after p.axes).
    glm::dvec3 lr = P[size_t(J("LeftUpLeg"))] - P[size_t(J("RightUpLeg"))];
    lr.y = 0.0;
    if (glm::length(lr) < 1e-6) return fail("the capture's hips have no width");
    const glm::dmat3 Y = rot_from_to(lr, glm::dvec3(1.0, 0.0, 0.0));
    p.calib.assign(size_t(nj), glm::dmat3(1.0));
    for (int j = 0; j < nj; ++j) p.calib[size_t(j)] = Y * G[size_t(j)];      // the standing pose = our rest
    // The limb bones: aimed the way ours point at rest, their hinge turned so the knee bends back and the elbow forward.
    auto rest_dir = [&](const char* from, const char* to) {
        const int a = skel.find(from), c = skel.find(to);
        return a < 0 || c < 0 ? glm::dvec3(0.0) : Ct * glm::dvec3(skel.rest_pos[size_t(c)] - skel.rest_pos[size_t(a)]);
    };
    const glm::dvec3 fwd = Ct * glm::dvec3(0.0, 0.0, -1.0);          // the character's forward in file axes
    struct Limb { const char* bone; const char* child; int hinge; glm::dvec3 flex; };
    const Limb limbs[] = {
        { "LeftUpLeg", "LeftLeg", 0, -fwd },   { "LeftLeg", "LeftFoot", 0, -fwd },
        { "RightUpLeg", "RightLeg", 1, -fwd }, { "RightLeg", "RightFoot", 1, -fwd },
        { "LeftArm", "LeftForeArm", 2, fwd },  { "LeftForeArm", "LeftHand", 2, fwd },
        { "RightArm", "RightForeArm", 3, fwd }, { "RightForeArm", "RightHand", 3, fwd },
    };
    for (const Limb& L : limbs) {
        const int j = J(L.bone), c = J(L.child);
        const glm::dvec3 d = rest_dir(L.bone, L.child);
        if (j < 0 || c < 0 || glm::length(d) < 1e-6) return fail(std::string("no limb ") + L.bone);
        glm::dvec3 x = glm::normalize(b.joints[size_t(c)].offset), h = hinge[L.hinge];
        h = glm::normalize(h - glm::dot(h, x) * x);
        const glm::dvec3 dw = glm::normalize(d);
        glm::dvec3 hw = glm::cross(dw, L.flex);
        if (glm::length(hw) < 1e-6) return fail(std::string("the rest pose's limb is along its bend: ") + L.bone);
        hw = glm::normalize(hw);
        const glm::dmat3 Bl(x, h, glm::cross(x, h)), Bw(dw, hw, glm::cross(dw, hw));
        p.calib[size_t(j)] = Bw * glm::transpose(Bl);
    }
    // The hands keep the wrist of the standing pose against their forearm (a hand at rest straight on the forearm
    // would bend 45 degrees at the wrist when the arm hangs).
    for (const char* S : { "Left", "Right" }) {
        const int h = J(std::string(S) + "Hand"), f = J(std::string(S) + "ForeArm");
        p.calib[size_t(h)] = p.calib[size_t(f)] * local_of(G, b, h);
    }
    if (rep) rep->frame = N;
    return true;
}

bool zip_read_file(const std::string& zip_path, const std::string& name, std::string& out, std::string* why) {
    mz_zip_archive z{};
    if (!mz_zip_reader_init_file(&z, zip_path.c_str(), 0)) { if (why) *why = "cannot open " + zip_path + " as a zip"; return false; }
    size_t n = 0;
    void* p = mz_zip_reader_extract_file_to_heap(&z, name.c_str(), &n, 0);
    if (!p) { mz_zip_reader_end(&z); if (why) *why = zip_path + " has no readable " + name; return false; }
    out.assign(static_cast<const char*>(p), n);
    mz_free(p);
    mz_zip_reader_end(&z);
    return true;
}

uint64_t file_fingerprint(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.good()) return 0;
    uint64_t h = 0x9E3779B97F4A7C15ull;
    std::vector<uint64_t> buf(1 << 17);
    uint64_t total = 0;
    while (f) {
        f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size() * 8));
        const size_t got = size_t(f.gcount());
        if (got == 0) break;
        if (got % 8) std::memset(reinterpret_cast<char*>(buf.data()) + got, 0, 8 - got % 8);
        for (size_t i = 0; i < (got + 7) / 8; ++i) {
            h ^= buf[i] + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
            h *= 0xFF51AFD7ED558CCDull;
        }
        total += got;
    }
    h ^= total;
    h ^= h >> 33;
    return h ? h : 1;
}

bool cook_lafan_clips(const std::string& zip_path, const SkeletonDef& skel, const CompressParams& cp, std::vector<RawClip>& raw,
                      std::vector<ClipInfo>& infos, std::vector<std::vector<uint8_t>>& blobs, LafanStats& st,
                      const LafanProgress& progress, const CookLog& log, std::string* why, int threads,
                      const std::atomic<bool>* cancel) {
    auto fail = [&](const std::string& m) { if (why) *why = m; return false; };
    const auto t0 = std::chrono::steady_clock::now();
    std::mutex mu;
    auto say = [&](float share, const char* words) { if (progress) { std::lock_guard<std::mutex> lk(mu); progress(share, words); } };
    auto note = [&](const std::string& s) { if (log) { std::lock_guard<std::mutex> lk(mu); log(s); } };
    say(0.0f, "reading the calibration take");
    RetargetParams rp = lafan_params();
    {
        std::string text, e;
        Bvh b;
        if (!zip_read_file(zip_path, lafan_calibration_take(), text, &e)) return fail(e);
        if (!parse_bvh(text, b, &e)) return fail(std::string(lafan_calibration_take()) + ": " + e);
        if (!lafan_calibrate(b, skel, rp, &st.calib, &e)) return fail("calibration: " + e);
        char line[200];
        std::snprintf(line, sizeof(line), "lafan: calibration on %s frame %d; knee hinge %.0f%% / %.0f%%, elbow hinge %.0f%% / %.0f%% of the bend",
                      lafan_calibration_take(), st.calib.frame, 100.0 * st.calib.knee_axis_share[0], 100.0 * st.calib.knee_axis_share[1],
                      100.0 * st.calib.elbow_axis_share[0], 100.0 * st.calib.elbow_axis_share[1]);
        note(line);
    }
    const std::vector<LafanTake> takes = lafan_takes();
    struct Out { std::vector<RawClip> raw; std::vector<std::vector<uint8_t>> blobs; std::string err; double read_s = 0.0; };
    std::vector<Out> outs(takes.size());
    std::atomic<int> next{0}, done{0};
    auto work = [&]() {
        for (;;) {
            const int i = next.fetch_add(1);
            if (i >= int(takes.size())) return;
            if (cancel && cancel->load()) { outs[size_t(i)].err = "cancelled"; ++done; continue; }
            Out& o = outs[size_t(i)];
            const LafanTake& tk = takes[size_t(i)];
            const auto r0 = std::chrono::steady_clock::now();
            std::string text, e;
            Bvh b;
            if (!zip_read_file(zip_path, tk.file, text, &e) || !parse_bvh(text, b, &e)) { o.err = std::string(tk.file) + ": " + e; ++done; continue; }
            text.clear();
            text.shrink_to_fit();
            o.read_s = secs_since(r0);
            RawClip whole;
            if (!retarget_bvh(b, 0, b.frames, skel, rp, whole, &e)) { o.err = std::string(tk.file) + ": " + e; ++done; continue; }
            const std::string base = "lafan_" + short_name(tk.file);
            std::vector<Span> spans;
            if (tk.tags & kTagJump) spans.push_back({ 0, whole.frames, 2 });
            else spans = cut_take(skel, whole);
            if ((tk.tags & kTagArmed) && !std::strcmp(tk.file, "aiming1_subject1.bvh")) {
                const auto [a, z] = aim_stand_span(skel, whole);
                if (z > a) {
                    RawClip c = sub_clip(whole, a, z);
                    c.info.name = "lafan_aim_stand";
                    c.info.loop = true;
                    c.info.tags = kTagAction;
                    c.info.provenance = std::string("LaFAN1 lafan1.zip/") + tk.file + " frames " + std::to_string(a + b.calibration_dropped) + ".." +
                                        std::to_string(z - 1 + b.calibration_dropped) + " (standing, aiming; retargeted on this machine)";
                    c.info.licence = kLicence;
                    finish_clip(skel, c, cp);
                    std::vector<uint8_t> blob;
                    if (validate_clip(skel, c).ok && build_runtime_clip(skel, c, cp, blob, &e)) {
                        note("lafan: aim pose lafan_aim_stand from " + std::string(tk.file) + " frames " + std::to_string(a) + ".." + std::to_string(z - 1));
                        o.blobs.push_back(std::move(blob));
                        o.raw.push_back(std::move(c));
                    }
                } else note(std::string("lafan: no standing aim found in ") + tk.file + " - the aim pose stays the built one");
            }
            for (size_t k = 0; k < spans.size(); ++k) {
                RawClip c = (spans[k].a == 0 && spans[k].b == whole.frames) ? whole : sub_clip(whole, spans[k].a, spans[k].b);
                char nm[96];
                std::snprintf(nm, sizeof(nm), "%s_%s%02zu", base.c_str(), spans[k].kind == 1 ? "id" : "p", k);
                c.info.name = (tk.tags & kTagJump) ? base : std::string(nm);
                c.info.loop = false;
                c.info.tags = tk.tags | (spans[k].kind == 1 ? uint32_t(kTagIdle) : 0u);
                c.info.provenance = std::string("LaFAN1 lafan1.zip/") + tk.file + " frames " + std::to_string(spans[k].a + b.calibration_dropped) + ".." +
                                    std::to_string(spans[k].b - 1 + b.calibration_dropped) + " (retargeted on this machine)";
                c.info.licence = kLicence;
                finish_clip(skel, c, cp);
                const ClipReport rep = validate_clip(skel, c);
                if (!rep.ok) { note(c.info.name + ": left out - " + rep.errors); continue; }
                std::vector<uint8_t> blob;
                if (!build_runtime_clip(skel, c, cp, blob, &e)) { o.err = c.info.name + ": " + e; break; }
                o.blobs.push_back(std::move(blob));
                o.raw.push_back(std::move(c));
            }
            const int d = ++done;
            char w[120];
            std::snprintf(w, sizeof(w), "%s (%d of %zu)", tk.file, d, takes.size());
            say(0.9f * float(d) / float(takes.size()), w);
        }
    };
    int nt = threads > 0 ? threads : int(std::thread::hardware_concurrency());
    nt = std::clamp(nt, 1, std::min(8, int(takes.size())));
    std::vector<std::thread> pool;
    for (int t = 1; t < nt; ++t) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
    raw.clear(); infos.clear(); blobs.clear();
    for (size_t i = 0; i < outs.size(); ++i) {
        if (!outs[i].err.empty()) return fail(outs[i].err);
        st.seconds_read += outs[i].read_s;
        for (size_t k = 0; k < outs[i].raw.size(); ++k) {
            st.frames += outs[i].raw[k].frames;
            st.clip_bytes += outs[i].blobs[k].size();
            infos.push_back(outs[i].raw[k].info);
            raw.push_back(std::move(outs[i].raw[k]));
            blobs.push_back(std::move(outs[i].blobs[k]));
        }
        ++st.takes;
    }
    st.clips = int(raw.size());
    st.seconds_cook = secs_since(t0);
    if (raw.empty()) return fail("no LaFAN clip was cooked");
    return true;
}

bool build_lafan_asset(const AnimAsset& base, const std::string& zip_path, AnimAsset& out, LafanStats& st,
                       const LafanProgress& progress, const CookLog& log, std::string* why, bool keep_base_locomotion,
                       int threads, const std::atomic<bool>* cancel) {
    auto fail = [&](const std::string& m) { if (why) *why = m; return false; };
    MotionDatabase db;
    if (!db.load(base.motion_blob.data(), base.motion_blob.size(), base.skeleton.rig_id(), why)) return false;
    std::vector<RawClip> raw;
    std::vector<ClipInfo> infos;
    std::vector<std::vector<uint8_t>> blobs;
    if (!cook_lafan_clips(zip_path, base.skeleton, CompressParams{}, raw, infos, blobs, st, progress, log, why, threads, cancel)) return false;
    if (progress) progress(0.92f, "motion database");
    const auto t0 = std::chrono::steady_clock::now();
    MotionBuildParams mp;
    MotionDatabaseBuilder add;
    if (!build_motion_features(base.skeleton, raw, mp, add, why)) return false;
    MotionDatabaseBuilder b;
    b.rig_id = base.skeleton.rig_id();
    b.rate = db.sample_rate();
    if (std::abs(add.rate - b.rate) > 1e-3f) return fail("the base database has another frame rate");
    for (int i = 0; i < MotionSchema::kHorizons; ++i) b.horizons[i] = mp.horizons[i];
    for (int g = 0; g < kFeatureGroups; ++g) b.group_weight[g] = mp.group_weight[g];
    // The base's ranges: its standing locomotion and its jumps out (LaFAN has both), the rest kept as it was.
    std::vector<int64_t> remap(db.frames(), -1);
    float rf[MotionSchema::kFeat];
    st.db_frames_before = db.frames();
    for (const MotionRange& r : db.ranges()) {
        // (kept: the generated sprints and their starts / stops - 6.4 - 7.5 m/s; LaFAN's sprints sustain 5.5, the game sprints at 6.8)
        const std::string& cn = r.clip >= 0 && size_t(r.clip) < base.clips.size() ? base.clips[size_t(r.clip)].name : std::string();
        const bool fast = cn.rfind("hy_sprint", 0) == 0;
        const bool replaced = !keep_base_locomotion && !fast && (r.tags & kTagCrouch) == 0 && (r.tags & (kTagLocomotion | kTagJump)) != 0;
        if (replaced) continue;
        MotionRange nr = r;
        nr.first = uint32_t(b.info.size());
        for (uint32_t f = r.first; f < r.first + r.count; ++f) {
            remap[f] = int64_t(b.info.size());
            db.raw_features(f, false, rf);
            b.raw.insert(b.raw.end(), rf, rf + MotionSchema::kFeat);
            b.info.push_back(db.info(f));
        }
        b.ranges.push_back(nr);
    }
    for (const MotionJump& j : db.jumps())
        if (remap[j.takeoff] >= 0 && remap[j.apex] >= 0 && remap[j.land] >= 0) {
            MotionJump nj = j;
            nj.takeoff = uint32_t(remap[j.takeoff]); nj.apex = uint32_t(remap[j.apex]); nj.land = uint32_t(remap[j.land]);
            b.jumps.push_back(nj);
        }
    // LaFAN's frames after them; its clips after the base's (every base clip keeps its index).
    const uint32_t f0 = uint32_t(b.info.size());
    const int32_t c0 = int32_t(base.clips.size());
    b.raw.insert(b.raw.end(), add.raw.begin(), add.raw.end());
    b.info.insert(b.info.end(), add.info.begin(), add.info.end());
    for (MotionRange r : add.ranges) { r.first += f0; r.clip += c0; b.ranges.push_back(r); }
    for (MotionJump j : add.jumps) { j.takeoff += f0; j.apex += f0; j.land += f0; b.jumps.push_back(j); }
    out = base;
    for (size_t i = 0; i < infos.size(); ++i) {
        out.clips.push_back(infos[i]);
        out.clip_blobs.push_back(std::move(blobs[i]));
    }
    out.motion_blob = b.serialize();
    MotionDatabase check;
    if (!check.load(out.motion_blob.data(), out.motion_blob.size(), base.skeleton.rig_id(), why)) return false;
    st.db_frames_after = check.frames();
    st.jumps = int(check.jumps().size());
    st.seconds_db = secs_since(t0);
    if (log) {
        char line[260];
        std::snprintf(line, sizeof(line), "lafan: %d takes -> %d clips, %d frames, %.1f MB compressed; database %zu -> %zu frames, %d jumps; "
                      "cruise forward %.2f sideways %.2f backward %.2f m/s; read %.1f s (all threads), cook %.1f s, database %.2f s",
                      st.takes, st.clips, st.frames, double(st.clip_bytes) / 1048576.0, st.db_frames_before, st.db_frames_after, st.jumps,
                      double(check.cruise_speed(false, 0)), double(check.cruise_speed(false, 1)), double(check.cruise_speed(false, 2)),
                      st.seconds_read, st.seconds_cook, st.seconds_db);
        log(line);
    }
    if (progress) progress(1.0f, "done");
    return true;
}

}  // namespace vibe::anim::offline
