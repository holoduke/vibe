// The clean locomotion backbone and LaFAN1 as filler (2026-12-12, agent "locodata"; anim/offline/bandai.h,
// docs/animation/locomotion_data.md). The datasets are not needed: the file-name rules, the skeleton's normalisation, the
// start split and the filler's cost bias are checked on made-up data.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "fixtures.h"
#include "anim/offline/bandai.h"
#include "anim/offline/motion_build.h"

#include <functional>
#include <random>

using namespace vibe::anim;
using namespace vibe::anim::offline;
using Catch::Matchers::WithinAbs;

namespace {

// A BVH of the datasets' shape: a still joint_Root over the hips, 6 channels on every joint, the dataset's joint names.
std::string backbone_like_bvh(bool root_moves) {
    struct J { const char* name; const char* parent; };
    const J joints[] = {
        { "joint_Root", "" }, { "Hips", "joint_Root" }, { "Spine", "Hips" }, { "Chest", "Spine" }, { "Neck", "Chest" }, { "Head", "Neck" },
        { "Shoulder_L", "Chest" }, { "UpperArm_L", "Shoulder_L" }, { "LowerArm_L", "UpperArm_L" }, { "Hand_L", "LowerArm_L" },
        { "Shoulder_R", "Chest" }, { "UpperArm_R", "Shoulder_R" }, { "LowerArm_R", "UpperArm_R" }, { "Hand_R", "LowerArm_R" },
        { "UpperLeg_L", "Hips" }, { "LowerLeg_L", "UpperLeg_L" }, { "Foot_L", "LowerLeg_L" }, { "Toes_L", "Foot_L" },
        { "UpperLeg_R", "Hips" }, { "LowerLeg_R", "UpperLeg_R" }, { "Foot_R", "LowerLeg_R" }, { "Toes_R", "Foot_R" },
    };
    const int n = int(std::size(joints));
    std::string s = "HIERARCHY\n";
    std::function<void(int, int)> emit = [&](int i, int d) {
        const std::string pad(size_t(d), '\t');
        s += pad + (d == 0 ? "ROOT " : "JOINT ") + joints[i].name + "\n" + pad + "{\n" + pad + "\tOFFSET " + (i == 1 ? "0 93 0" : i == 0 ? "0 0 0" : "10 0 0") + "\n" +
             pad + "\tCHANNELS 6 Xposition Yposition Zposition Zrotation Xrotation Yrotation\n";
        bool leaf = true;
        for (int c = 0; c < n; ++c)
            if (std::string(joints[c].parent) == joints[i].name) { leaf = false; emit(c, d + 1); }
        if (leaf) s += pad + "\tEnd Site\n" + pad + "\t{\n" + pad + "\t\tOFFSET 0 0 0\n" + pad + "\t}\n";
        s += pad + "}\n";
    };
    emit(0, 0);
    s += "MOTION\nFrames: 3\nFrame Time: 0.0333333\n";
    for (int f = 0; f < 3; ++f) {
        for (int j = 0; j < n; ++j) {
            double v[6] = { 0, 0, 0, 0, 0, 0 };
            if (j == 0 && root_moves) v[0] = 4.0 * f;
            if (j == 1) { v[0] = 1.0 * f; v[1] = 93.0; v[2] = 5.0 * f; }
            for (double x : v) s += std::to_string(x) + " ";
        }
        s += "\n";
    }
    return s;
}

}  // namespace

TEST_CASE("backbone: which files are cooked, under which names and tags", "[anim][backbone]") {
    uint32_t tags = 0;
    bool run = true;
    CHECK(backbone_clip_name("dataset-2_walk_normal_003", &tags, &run) == "loco_walk_normal_003");
    CHECK(tags == kTagLocomotion);
    CHECK_FALSE(run);
    CHECK(backbone_clip_name("dataset-2_walk-turn-left_normal_012", &tags) == "loco_turnl_normal_012");
    CHECK(tags == (kTagLocomotion | kTagTransition));
    CHECK(backbone_clip_name("dataset-2_walk-turn-right_normal_001", &tags) == "loco_turnr_normal_001");
    CHECK(backbone_clip_name("dataset-2_run_normal_041", &tags, &run) == "loco_run_normal_041");
    CHECK(tags == (kTagLocomotion | kTagShortTake));
    CHECK(run);
    CHECK(backbone_clip_name("dataset-1_walk-back_active_001", &tags) == "loco_back_active_001");
    CHECK(tags == kTagLocomotion);
    // acted gaits, other contents, the one-second stubs' style and other files: not cooked
    for (const char* s : { "dataset-2_walk_elderly_001", "dataset-2_walk_active_001", "dataset-2_run_active_003", "dataset-2_run_exhausted_004", "dataset-2_walk_feminine_002", "dataset-2_walk_masculine_002",
                           "dataset-2_wave-both-hands_normal_001", "dataset-1_walk-back_normal_001", "dataset-1_walk-back_sad_001", "dataset-1_walk_normal_001",
                           "dataset-1_dash_angry_001", "readme", "dataset-3_walk_normal_001" })
        CHECK(backbone_clip_name(s).empty());
    // no clip of the backbone carries a dataset's name (the owner's rule: names only in licence text and loader file names)
    for (const char* s : { "dataset-2_walk_normal_003", "dataset-2_run_normal_001", "dataset-1_walk-back_masculinity_001" }) {
        const std::string n = backbone_clip_name(s);
        CHECK(n.rfind("loco_", 0) == 0);
        CHECK(n.find("andai") == std::string::npos);
        CHECK(n.find("amco") == std::string::npos);
        CHECK(n.find("dataset") == std::string::npos);
    }
    CHECK(std::string(kBackboneLicence).find("CC BY-NC 4.0") != std::string::npos);
}

TEST_CASE("backbone: the datasets' skeleton is made into the retarget's shape", "[anim][backbone]") {
    Bvh b;
    std::string why;
    REQUIRE(parse_bvh(backbone_like_bvh(false), b, &why));
    REQUIRE(b.joints.size() == 22);
    REQUIRE(backbone_normalise(b, &why));
    CHECK(b.joints.size() == 21);
    CHECK(b.joints[0].name == "Hips");
    CHECK(b.joints[0].parent == -1);
    for (const char* n : { "Spine", "Spine1", "Neck", "Head", "LeftShoulder", "LeftArm", "LeftForeArm", "LeftHand", "RightHand", "LeftUpLeg", "LeftLeg",
                           "LeftFoot", "LeftToe", "RightUpLeg", "RightLeg", "RightFoot", "RightToe" })
        CHECK(b.find(n) >= 0);
    CHECK(b.find("Chest") < 0);
    CHECK(b.joints[size_t(b.find("Spine1"))].parent == b.find("Spine"));
    CHECK(b.joints[size_t(b.find("LeftUpLeg"))].parent == 0);
    // the hips are the root now: their position channels are the body's path (bvh_fk ignores a child's)
    std::vector<glm::dmat3> G;
    std::vector<glm::dvec3> P;
    bvh_fk(b, 2, G, P);
    CHECK_THAT(P[0].x, WithinAbs(2.0, 1e-9));
    CHECK_THAT(P[0].z, WithinAbs(10.0, 1e-9));
    // every name the bone map asks for is there
    for (const BoneMap& m : backbone_params().map) CHECK(b.find(m.source) >= 0);
    bool spine2 = false;
    for (const BoneMap& m : backbone_params().map) spine2 |= m.target == "Spine2";
    CHECK_FALSE(spine2);
    // a root that moves is not dropped silently
    Bvh moving;
    REQUIRE(parse_bvh(backbone_like_bvh(true), moving, &why));
    CHECK_FALSE(backbone_normalise(moving, &why));
}

TEST_CASE("backbone: a take that begins standing gives its start a clip of its own", "[anim][backbone]") {
    const SkeletonDef s = fx::make_skeleton();
    RawClip c = fx::make_clip(s, "t", 240, 30.0f, 0.0f);
    // standing for 1 s, speeding up over 1 s to 1.2 m/s, then walking on
    float z = 0.0f;
    for (int f = 0; f < c.frames; ++f) {
        const float t = float(f) / 30.0f, v = t < 1.0f ? 0.0f : t < 2.0f ? 1.2f * (t - 1.0f) : 1.2f;
        z -= v / 30.0f;
        c.at(f, 0).t = glm::vec3(0.0f, 0.0f, z);
    }
    const int cut = start_split(c);
    CHECK(cut > 45);                   // past where it reaches 80 % of its pace (1.8 s = frame 54, less the speed's window) ...
    CHECK(cut < 90);                   // ... plus 0.3 s
    // a take already walking at its start: none
    RawClip w = fx::make_move_clip(s, "w", 240, 30.0f, { 0.0f, -1.2f }, kTagLocomotion);
    CHECK(start_split(w) == 0);
}

TEST_CASE("backbone: LaFAN1 keeps the clean backbone and becomes filler", "[anim][backbone][lafan]") {
    // the base's ranges LaFAN1 leaves searchable
    CHECK(lafan_keeps_base_range(kTagLocomotion, "loco_walk_normal_003"));
    CHECK(lafan_keeps_base_range(kTagLocomotion | kTagTransition, "StartStop_FW"));
    CHECK(lafan_keeps_base_range(kTagLocomotion | kTagIdle, "Neutral_ID"));
    CHECK(lafan_keeps_base_range(kTagLocomotion | kTagShortTake, "hy_sprint_a"));
    CHECK(lafan_keeps_base_range(kTagCrouch, "Crouched_FW"));
    CHECK(lafan_keeps_base_range(kTagAction, "sit_down"));
    CHECK_FALSE(lafan_keeps_base_range(kTagLocomotion, "Rushed_FW"));
    CHECK_FALSE(lafan_keeps_base_range(kTagLocomotion | kTagShortTake, "cmu_09_01"));
    CHECK_FALSE(lafan_keeps_base_range(kTagJump, "TwoFootJump_FW"));
    // LaFAN's own: filler, but its jumps (the only standing jumps left)
    CHECK(lafan_range_tags(kTagLocomotion) == kTagFiller);
    CHECK(lafan_range_tags(kTagLocomotion | kTagArmed) == kTagFiller);
    CHECK(lafan_range_tags(kTagJump) == 0u);
    CHECK(kLafanCookVersion >= 3);
}

TEST_CASE("motion: a filler range costs more and wins only where the backbone has nothing close", "[anim][motion][backbone]") {
    // Two identical forward walks, the second tagged filler; a slower walk only as filler.
    const SkeletonDef s = fx::make_skeleton();
    std::vector<RawClip> clips;
    clips.push_back(fx::make_move_clip(s, "clean", 300, 30.0f, { 0.0f, -1.2f }, kTagLocomotion));
    clips.push_back(fx::make_move_clip(s, "filler", 300, 30.0f, { 0.0f, -1.2f }, kTagLocomotion | kTagFiller));
    clips.push_back(fx::make_move_clip(s, "filler_slow", 300, 30.0f, { 0.0f, -0.4f }, kTagLocomotion | kTagFiller));
    std::vector<uint8_t> blob;
    std::string why;
    REQUIRE(build_motion_database(s, clips, MotionBuildParams{}, blob, nullptr, &why));
    MotionDatabase db;
    REQUIRE(db.load(blob.data(), blob.size(), s.rig_id(), &why));
    auto query = [](glm::vec2 vel) {
        MotionQuery q;
        for (int h = 0; h < MotionSchema::kHorizons; ++h) {
            const float t = float(h + 1) / 3.0f;
            q.raw[15 + 2 * h] = vel.x * t; q.raw[16 + 2 * h] = vel.y * t;
            q.raw[21 + 2 * h] = 0.0f;      q.raw[22 + 2 * h] = -1.0f;
        }
        q.group_weight[kFootPos] = q.group_weight[kFootVel] = q.group_weight[kHipVel] = 0.0f;
        return q;
    };
    auto clip_of = [&](const MotionMatch& m) { return m.frame < 0 ? std::string("none") : clips[size_t(db.range_of(uint32_t(m.frame)).clip)].info.name; };
    CHECK(MotionQuery{}.filler_cost == MotionQuery::kDefaultFillerCost);
    // the same motion in both: the clean one, and its cost is the clean one's
    MotionQuery q = query({ 0.0f, -1.2f });
    const MotionMatch a = db.search(q);
    CHECK(clip_of(a) == "clean");
    // the cost of a filler frame is its features' + the bias (cost(), the reference search and the fast one agree)
    const MotionRange& fr = db.ranges()[1];
    const uint32_t ff = fr.first + fr.head + 10;
    float groups = 0.0f;
    const MotionMatch fc = db.cost(q, ff, false);
    for (float g : fc.group_cost) groups += g;
    CHECK_THAT(fc.cost, WithinAbs(groups + q.filler_cost, 1e-4));
    // a slow walk: only the filler has it close - it wins when the clean walk is further than the bias
    q = query({ 0.0f, -0.4f });
    const MotionMatch slow = db.search(q);
    CHECK(clip_of(slow) == "filler_slow");
    // a huge bias: the clean walk wins everything
    q.filler_cost = 1e6f;
    CHECK(clip_of(db.search(q)) == "clean");
    // no bias: the filler is just another clip
    q = query({ 0.0f, -1.2f });
    q.filler_cost = 0.0f;
    const MotionMatch tie = db.search(q);
    CHECK_THAT(tie.cost, WithinAbs(a.cost, 1e-5));
    // fast search == reference with the bias, on random queries
    std::mt19937 rng(77);
    std::uniform_real_distribution<float> u(-2.0f, 2.0f), w(0.0f, 2.0f), b(0.0f, 3.0f);
    for (int it = 0; it < 40; ++it) {
        MotionQuery r;
        for (float& v : r.raw) v = u(rng);
        for (float& g : r.group_weight) g = w(rng);
        r.filler_cost = b(rng);
        const MotionMatch fast = db.search(r), ref = db.search_reference(r);
        REQUIRE(fast.frame >= 0);
        CHECK_THAT(fast.cost, WithinAbs(ref.cost, 1e-3f * std::max(1.0f, ref.cost)));
        CHECK_THAT(db.cost(r, uint32_t(fast.frame), fast.mirrored).cost, WithinAbs(fast.cost, 1e-4f * std::max(1.0f, fast.cost)));
    }
}

TEST_CASE("backbone: clips appended to a cooked asset keep every index, the database the chosen ranges", "[anim][backbone]") {
    fx::SetFixture base;
    const size_t n0 = base.asset.clips.size();
    std::vector<RawClip> raw;
    raw.push_back(fx::make_move_clip(base.m.skel, "loco_walk_normal_001", 200, 30.0f, { 0.0f, -1.1f }, kTagLocomotion));
    raw.push_back(fx::make_move_clip(base.m.skel, "loco_run_normal_001", 120, 30.0f, { 0.0f, -3.0f }, kTagLocomotion | kTagShortTake));
    std::vector<std::vector<uint8_t>> blobs(raw.size());
    std::string why;
    for (size_t i = 0; i < raw.size(); ++i) REQUIRE(build_runtime_clip(base.m.skel, raw[i], CompressParams{}, blobs[i], &why));
    AnimAsset out;
    AppendStats st;
    // keep everything but the base's runs; the run gets the filler tag
    const auto keep = [](const MotionRange&, const ClipInfo& ci) { return ci.name != "run_f"; };
    const auto extra = [&](const MotionRange& r) { return raw[size_t(r.clip)].info.name.find("_run_") != std::string::npos ? uint32_t(kTagFiller) : 0u; };
    REQUIRE(append_to_asset(base.asset, raw, blobs, keep, extra, out, &st, &why));
    REQUIRE(out.clips.size() == n0 + 2);
    for (size_t i = 0; i < n0; ++i) CHECK(out.clips[i].name == base.asset.clips[i].name);
    CHECK(out.clips[n0].name == "loco_walk_normal_001");
    MotionDatabase db;
    REQUIRE(db.load(out.motion_blob.data(), out.motion_blob.size(), out.skeleton.rig_id(), &why));
    CHECK(st.frames_before == base.m.db.frames());
    CHECK(st.frames_after == db.frames());
    CHECK(db.frames() == base.m.db.frames() - 300 + 200 + 120);
    bool run_f = false, walk = false, run_filler = false;
    for (const MotionRange& r : db.ranges()) {
        const std::string& n = out.clips[size_t(r.clip)].name;
        run_f |= n == "run_f";
        walk |= n == "loco_walk_normal_001" && (r.tags & kTagFiller) == 0;
        run_filler |= n == "loco_run_normal_001" && (r.tags & kTagFiller) != 0;
    }
    CHECK_FALSE(run_f);
    CHECK(walk);
    CHECK(run_filler);
    // the result loads as a set
    AnimationSet set;
    CHECK(set.init(out, &why));
}
