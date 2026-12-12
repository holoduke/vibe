#include "anim/offline/bandai.h"

#include "anim/motion_db.h"
#include "anim/offline/motion_build.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>

namespace vibe::anim::offline {

namespace {

const char* kCalibStand[3] = { "", "dataset-1_respond_normal_001", "dataset-2_raise-up-both-hands_normal_001" };
const char* kCalibMove[3] = { "", "dataset-1_walk_active_001", "dataset-2_walk_normal_001" };

std::string set_file(const std::string& root, int set, const std::string& stem) {
    return root + "/" + kBandaiSetDir + std::to_string(set) + "/data/" + stem + ".bvh";
}

// The root's ground speed per frame (m/s, a window of +-3 frames).
std::vector<float> ground_speed(const RawClip& c) {
    std::vector<float> s(size_t(c.frames), 0.0f);
    for (int f = 0; f < c.frames; ++f) {
        const int a = std::max(f - 3, 0), b = std::min(f + 3, c.frames - 1);
        const glm::vec3 d = c.at(b, 0).t - c.at(a, 0).t;
        s[size_t(f)] = std::sqrt(d.x * d.x + d.z * d.z) * c.info.sample_rate / float(std::max(b - a, 1));
    }
    return s;
}

bool load_normalised(const std::string& path, Bvh& b, std::string* why) {
    std::string e;
    if (!load_bvh(path, b, &e) || !backbone_normalise(b, &e)) { if (why) *why = path + ": " + e; return false; }
    return true;
}

}  // namespace

std::string backbone_clip_name(const std::string& stem, uint32_t* tags, bool* run) {
    // dataset-<set>_<content>_<style>_<id>
    if (stem.size() < 11 || stem.compare(0, 8, "dataset-") != 0) return "";
    const int set = stem[8] - '0';
    const size_t a = stem.find('_'), z = stem.rfind('_');
    if (a == std::string::npos || z == std::string::npos || z <= a) return "";
    const size_t m = stem.rfind('_', z - 1);
    if (m == std::string::npos || m <= a) return "";
    const std::string content = stem.substr(a + 1, m - a - 1), style = stem.substr(m + 1, z - m - 1), id = stem.substr(z + 1);
    uint32_t t = kTagLocomotion;
    bool r = false;
    std::string kind;
    if (set == 2 && style == "normal") {
        if (content == "walk") kind = "walk";
        else if (content == "walk-turn-left") { kind = "turnl"; t |= kTagTransition; }
        else if (content == "walk-turn-right") { kind = "turnr"; t |= kTagTransition; }
        else if (content == "run") { kind = "run"; t |= kTagShortTake; r = true; }
    } else if (set == 1 && content == "walk-back" && (style == "active" || style == "masculinity")) {
        kind = "back";
    }
    if (kind.empty()) return "";
    if (tags) *tags = t;
    if (run) *run = r;
    return "loco_" + kind + "_" + style + "_" + id;
}

std::vector<BackboneTake> backbone_takes(const std::string& root) {
    std::vector<BackboneTake> v;
    for (int set = 1; set <= 2; ++set) {
        const std::filesystem::path dir = std::filesystem::path(root) / (std::string(kBandaiSetDir) + std::to_string(set)) / "data";
        std::error_code ec;
        std::vector<std::string> stems;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec))
            if (e.is_regular_file() && e.path().extension() == ".bvh") stems.push_back(e.path().stem().string());
        std::sort(stems.begin(), stems.end());
        for (const std::string& s : stems) {
            BackboneTake t;
            t.name = backbone_clip_name(s, &t.tags, &t.run);
            if (t.name.empty()) continue;
            t.path = std::string(kBandaiSetDir) + std::to_string(set) + "/data/" + s + ".bvh";
            t.set = set;
            v.push_back(t);
        }
    }
    return v;
}

bool backbone_normalise(Bvh& b, std::string* why) {
    auto fail = [&](const std::string& m) { if (why) *why = m; return false; };
    static const std::map<std::string, std::string> names = {
        { "Hips", "Hips" }, { "Spine", "Spine" }, { "Chest", "Spine1" }, { "Neck", "Neck" }, { "Head", "Head" },
        { "Shoulder_L", "LeftShoulder" }, { "UpperArm_L", "LeftArm" }, { "LowerArm_L", "LeftForeArm" }, { "Hand_L", "LeftHand" },
        { "Shoulder_R", "RightShoulder" }, { "UpperArm_R", "RightArm" }, { "LowerArm_R", "RightForeArm" }, { "Hand_R", "RightHand" },
        { "UpperLeg_L", "LeftUpLeg" }, { "LowerLeg_L", "LeftLeg" }, { "Foot_L", "LeftFoot" }, { "Toes_L", "LeftToe" },
        { "UpperLeg_R", "RightUpLeg" }, { "LowerLeg_R", "RightLeg" }, { "Foot_R", "RightFoot" }, { "Toes_R", "RightToe" },
    };
    if (b.joints.empty()) return fail("no joints");
    if (b.joints[0].name == "joint_Root") {
        if (b.joints.size() < 2 || b.joints[1].parent != 0 || b.joints[1].name != "Hips") return fail("joint_Root is not the hips' parent");
        for (size_t j = 2; j < b.joints.size(); ++j) if (b.joints[j].parent == 0) return fail("joint_Root has another child");
        if (glm::length(b.joints[0].offset) > 1e-9) return fail("joint_Root is offset");
        const Bvh::Joint& r = b.joints[0];
        for (int f = 0; f < b.frames; ++f)
            for (size_t k = 0; k < r.channels.size(); ++k)
                if (std::fabs(b.at(f, r.first_channel + int(k))) > 1e-4) return fail("joint_Root moves (frame " + std::to_string(f) + ")");
        b.joints.erase(b.joints.begin());
        for (Bvh::Joint& j : b.joints) j.parent = j.parent <= 0 ? -1 : j.parent - 1;
    }
    for (Bvh::Joint& j : b.joints) {
        const auto it = names.find(j.name);
        if (it != names.end()) j.name = it->second;
    }
    for (const auto& [from, to] : names) if (b.find(to) < 0) return fail("the capture has no joint " + from);
    if (b.joints[0].name != "Hips") return fail("the hips are not the root");
    return true;
}

RetargetParams backbone_params() {
    RetargetParams p = lafan_params();
    // (the plain walks' carrying knee: 24 degrees on average, its straightest 5 % of frames 5 - 100STYLE's plain walk 10, LaFAN1's
    //  after its unbend 13 - 20 (vibe_animgait clips). The same rule as LaFAN1's: 8 degrees off every bend, half of one under 16.)
    p.knee_unbend = 8.0f;
    p.ground_percentile = 0.3f;
    std::vector<BoneMap> map;
    for (const BoneMap& m : p.map) if (m.target != "Spine2") map.push_back(m);      // (two spine joints: our Spine2 follows Spine1)
    p.map = map;
    return p;
}

bool backbone_calibrate(const Bvh& stand, const Bvh& move, const SkeletonDef& skel, RetargetParams& p, LafanCalibration* rep, std::string* why) {
    if (stand.columns != move.columns || stand.joints.size() != move.joints.size()) { if (why) *why = "the two takes have different skeletons"; return false; }
    // (only the first 0.4 s of `stand`: a gesture take begins with the performer standing at rest; its stillest frame later on
    //  can be with the arms up and the trunk leaning back - and that lean would become a forward lean in every clip)
    Bvh both = stand;
    both.frames = std::min(stand.frames, 12);
    both.data.resize(size_t(both.frames) * size_t(both.columns));
    both.data.insert(both.data.end(), move.data.begin(), move.data.end());
    both.frames += move.frames;
    return lafan_calibrate(both, skel, p, rep, why);
}

TakePosture take_posture(const SkeletonDef& skel, const RawClip& c) {
    TakePosture o;
    const std::vector<float> sp = ground_speed(c);
    std::vector<float> tr, kn;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    int bent = 0;
    double ts = 0.0, ks = 0.0, ss = 0.0;
    for (int f = 0; f < c.frames; ++f) {
        clip_fk(skel, c, f, rot, pos);
        const FramePosture p = frame_posture(skel, pos);
        if (!lafan_upright(p, sp[size_t(f)])) ++bent;
        tr.push_back(p.trunk);
        kn.push_back(p.knee);
        ts += p.trunk; ks += p.knee; ss += sp[size_t(f)];
    }
    if (tr.empty()) return o;
    const double n = double(tr.size());
    std::sort(tr.begin(), tr.end());
    std::sort(kn.begin(), kn.end());
    o.trunk_mean = float(ts / n);
    o.trunk_p95 = tr[tr.size() * 95 / 100];
    o.knee_mean = float(ks / n);
    o.knee_p05 = kn[kn.size() * 5 / 100];
    o.speed = float(ss / n);
    o.bent_share = float(bent) / float(n);
    return o;
}

int start_split(const RawClip& c) {
    const std::vector<float> s = ground_speed(c);
    const int n = c.frames, half = int(0.5f * c.info.sample_rate);
    if (n < 4 * half) return 0;
    float first = 0.0f;
    for (int f = 0; f < half; ++f) first += s[size_t(f)];
    if (first / float(half) >= 0.5f) return 0;
    std::vector<float> sorted = s;
    std::sort(sorted.begin(), sorted.end());
    const float target = 0.8f * sorted[sorted.size() / 2];
    int f = 0;
    while (f < n && s[size_t(f)] < target) ++f;
    f += int(0.3f * c.info.sample_rate);
    return f + 2 * half <= n ? f : 0;      // (the rest at least a second long)
}

bool cook_backbone_clips(const std::string& root, const SkeletonDef& skel, const CompressParams& cp, std::vector<RawClip>& raw,
                         std::vector<std::vector<uint8_t>>& blobs, BackboneStats& st, const CookLog& log, std::string* why) {
    auto fail = [&](const std::string& m) { if (why) *why = m; return false; };
    const auto t0 = std::chrono::steady_clock::now();
    RetargetParams rp[3];
    for (int set = 1; set <= 2; ++set) {
        Bvh s, m;
        if (!load_normalised(set_file(root, set, kCalibStand[set]), s, why) || !load_normalised(set_file(root, set, kCalibMove[set]), m, why)) return false;
        rp[set] = backbone_params();
        std::string e;
        if (!backbone_calibrate(s, m, skel, rp[set], &st.calib[set - 1], &e)) return fail("calibration of set " + std::to_string(set) + ": " + e);
        if (log) {
            char line[220];
            const LafanCalibration& c = st.calib[set - 1];
            std::snprintf(line, sizeof(line), "backbone: set %d calibrated on %s frame %d; knee hinge %.0f%% / %.0f%%, elbow hinge %.0f%% / %.0f%% of the bend",
                          set, kCalibStand[set], c.frame, 100.0 * c.knee_axis_share[0], 100.0 * c.knee_axis_share[1], 100.0 * c.elbow_axis_share[0],
                          100.0 * c.elbow_axis_share[1]);
            log(line);
        }
    }
    const std::vector<BackboneTake> takes = backbone_takes(root);
    if (takes.empty()) return fail("no takes under " + root);
    raw.clear();
    blobs.clear();
    for (const BackboneTake& tk : takes) {
        Bvh b;
        std::string e;
        if (!load_normalised(root + "/" + tk.path, b, &e)) { if (log) log("backbone: skipped " + e); ++st.left_out; continue; }
        RetargetParams p = rp[tk.set];
        if (tk.run) { p.ground_percentile = 0.06f; p.contact = cmu_params().contact; }
        RawClip whole;
        if (!retarget_bvh(b, 0, b.frames, skel, p, whole, &e)) return fail(tk.path + ": " + e);
        std::vector<std::pair<int, int>> spans;
        const int cut = (tk.tags & kTagTransition) ? 0 : start_split(whole);
        if (cut > 0) spans = { { 0, cut }, { cut, whole.frames } };
        else spans = { { 0, whole.frames } };
        ++st.takes;
        for (size_t k = 0; k < spans.size(); ++k) {
            RawClip c = spans.size() == 1 ? whole : sub_clip(whole, spans[k].first, spans[k].second);
            const bool start = spans.size() == 2 && k == 0;
            c.info.name = tk.name + (start ? "_start" : "");
            c.info.loop = false;
            c.info.tags = tk.tags | (start ? uint32_t(kTagTransition) : 0u);
            c.info.provenance = "Bandai-Namco-Research-Motiondataset-" + std::to_string(tk.set) + " " + tk.path.substr(tk.path.rfind('/') + 1) +
                                " frames " + std::to_string(spans[k].first + b.calibration_dropped) + ".." +
                                std::to_string(spans[k].second - 1 + b.calibration_dropped) + " (retargeted)";
            c.info.licence = kBackboneLicence;
            if (cp.limit_joints) { spread_pops(skel, c); limit_joints(skel, c); }
            relabel_contacts_strict(skel, c);
            const TakePosture tp = take_posture(skel, c);
            char line[260];
            std::snprintf(line, sizeof(line), "%-28s %4d frames %5.2f m/s  trunk %5.1f (p95 %5.1f)  knee %5.1f (p5 %4.1f)  bent %4.1f%%", c.info.name.c_str(), c.frames,
                          double(tp.speed), double(tp.trunk_mean), double(tp.trunk_p95), double(tp.knee_mean), double(tp.knee_p05), 100.0 * double(tp.bent_share));
            if (tp.bent_share > kBackboneMaxBentShare) { if (log) log(std::string(line) + "  LEFT OUT (not upright)"); ++st.left_out; continue; }
            const ClipReport rep = validate_clip(skel, c);
            if (!rep.ok) { if (log) log(std::string(line) + "  LEFT OUT: " + rep.errors); ++st.left_out; continue; }
            std::vector<uint8_t> blob;
            if (!build_runtime_clip(skel, c, cp, blob, why)) return false;
            if (log) log(line);
            st.frames += c.frames;
            st.clip_bytes += blob.size();
            blobs.push_back(std::move(blob));
            raw.push_back(std::move(c));
        }
    }
    st.clips = int(raw.size());
    st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (raw.empty()) return fail("no backbone clip was cooked");
    return true;
}

bool build_backbone_asset(const AnimAsset& base, const std::string& root, AnimAsset& out, BackboneStats& st, const CookLog& log, std::string* why) {
    for (const ClipInfo& c : base.clips)
        if (c.name.rfind("loco_", 0) == 0) { if (why) *why = "the base asset already has the backbone (" + c.name + "): cook from one without it"; return false; }
    std::vector<RawClip> raw;
    std::vector<std::vector<uint8_t>> blobs;
    if (!cook_backbone_clips(root, base.skeleton, CompressParams{}, raw, blobs, st, log, why)) return false;
    AppendStats as;
    if (!append_to_asset(base, raw, blobs, {}, {}, out, &as, why)) return false;
    st.db_frames_before = as.frames_before;
    st.db_frames_after = as.frames_after;
    if (log) {
        char line[260];
        std::snprintf(line, sizeof(line), "backbone: %d takes -> %d clips (%d left out), %d frames (%.1f min), %.1f MB compressed; database %zu -> %zu frames; "
                      "cruise forward %.2f sideways %.2f backward %.2f m/s; %.1f s",
                      st.takes, st.clips, st.left_out, st.frames, double(st.frames) / 30.0 / 60.0, double(st.clip_bytes) / 1048576.0, st.db_frames_before,
                      st.db_frames_after, double(as.cruise[0]), double(as.cruise[1]), double(as.cruise[2]), st.seconds);
        log(line);
    }
    return true;
}

}  // namespace vibe::anim::offline
