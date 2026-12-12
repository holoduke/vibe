#pragma once
// LaFAN1 (Ubisoft La Forge's animation dataset) as the base locomotion of the motion-matching database (2026-12-11,
// agent "lafan"; docs/animation/lafan.md).
//
// LICENCE: CC BY-NC-ND 4.0. Vibe is non-commercial, but NoDerivatives forbids SHARING adapted material - a retargeted or
// cooked database made from it. So nothing made from LaFAN1 is ever in the repository or a release: the game (or
// vibe_animcook) reads the UNMODIFIED lafan1.zip on the player's own machine and writes the result into the player's
// cache folder (cache/anim). The licence allows producing adapted material for non-commercial use as long as it is
// not shared.
//
// What happens here (offline code, run by the game at its first start and by vibe_animcook):
//   1. The chosen takes (lafan_takes) are read straight from the zip (miniz) and parsed, several on threads at once.
//   2. A calibration pose is made (lafan_calibrate): the capture's zero pose has every bone along its parent's x, so
//      "rest" is built - each limb bone aimed the way ours points at rest, its hinge (the knee's, the elbow's axis,
//      found from the capture's own bends) turned to bend the way ours does; the rest from a frame where the
//      performer stands still, the facing taken off.
//   3. Each take is retargeted (retarget_bvh with that calibration; legs scaled to ours), cut into pieces (standing
//      still / moving; crouched or lying frames left out), joint ranges eased, contacts labelled, compressed.
//   4. build_lafan_asset: the base asset (soldier.qanim as shipped) with the LaFAN clips appended and the motion
//      database rebuilt - the base's standing locomotion and jumps replaced by LaFAN's, everything else (crouch,
//      actions, seats, talk, the clip indices) kept as it was.
#include "anim/asset.h"
#include "anim/offline/cook.h"
#include "anim/offline/raw_clip.h"
#include "anim/offline/retarget.h"

#include <atomic>
#include <functional>

namespace vibe::anim::offline {

struct LafanTake {
    const char* file;       // in the zip
    uint32_t    tags;       // kTagLocomotion (cut into idle / moving pieces) or kTagJump (whole)
};
// The takes cooked: walking, running, sprinting (every direction, starts, stops, turns), jumping, aimed walking.
// Only clean locomotion: walk3 and walk4 (each performer walks in a style of his own there - hunched, head bowed: lafan.cpp)
// and every take of another kind (obstacles, dance, fight, falls, pushes, ground work, multipleActions) are not cooked.
std::vector<LafanTake> lafan_takes();
// The take the calibration pose and the hinge axes are measured on (it starts with the performer standing still).
const char* lafan_calibration_take();

// Bone map, axes and contact rule (no calibration yet).
RetargetParams lafan_params();

struct LafanCalibration {
    int   frame = 0;                 // the frame of the calibration take used as the standing pose
    float knee_axis_share[2] = {};   // how much of the knees' bend is about the hinge found (1 = all): left, right
    float elbow_axis_share[2] = {};
};
// Fills p.calib for the capture skeleton of `b` (see the top of this file).
bool lafan_calibrate(const Bvh& b, const SkeletonDef& skel, RetargetParams& p, LafanCalibration* rep = nullptr, std::string* why = nullptr);

// Reading the zip. Each file is read whole into memory (the largest take is 6.5 MB).
bool zip_read_file(const std::string& zip_path, const std::string& name, std::string& out, std::string* why = nullptr);

struct LafanStats {
    int    takes = 0, clips = 0, frames = 0;
    double seconds_read = 0.0, seconds_cook = 0.0, seconds_db = 0.0;
    size_t clip_bytes = 0;
    size_t db_frames_before = 0, db_frames_after = 0;
    int    jumps = 0;
    LafanCalibration calib;
};
// progress(share 0..1, words); may be called from worker threads (one at a time).
using LafanProgress = std::function<void(float, const char*)>;

// The LaFAN clips on `skel` (step 1 - 3). `raw` gets the uncompressed clips (for the motion database), `infos` / `blobs`
// the runtime clips. threads 0 = the machine's cores (at most 8).
bool cook_lafan_clips(const std::string& zip_path, const SkeletonDef& skel, const CompressParams& cp, std::vector<RawClip>& raw,
                      std::vector<ClipInfo>& infos, std::vector<std::vector<uint8_t>>& blobs, LafanStats& st,
                      const LafanProgress& progress = {}, const CookLog& log = {}, std::string* why = nullptr, int threads = 0,
                      const std::atomic<bool>* cancel = nullptr);

// Step 4: `base` + LaFAN -> `out`. keep_base_locomotion: the base's standing locomotion and jumps stay searchable too
// (a comparison; default: replaced).
bool build_lafan_asset(const AnimAsset& base, const std::string& zip_path, AnimAsset& out, LafanStats& st,
                       const LafanProgress& progress = {}, const CookLog& log = {}, std::string* why = nullptr,
                       bool keep_base_locomotion = false, int threads = 0, const std::atomic<bool>* cancel = nullptr);

// UPRIGHT ENOUGH TO BE PART OF A GAIT (2026-12-12, agent "gait"; the owner: "the animations of our player are drunk ... our pose
// is too crumbled"). The takes are four minutes of a performer acting a script: between the walks he bends over to get his
// breath (hands on the knees after a sprint: the trunk 45 - 65 degrees forward), looks at the floor, walks bent as an
// old man. The cook cut out only frames with the hips low; these kept the hips high and went into the database as
// idles and walks - the player stood bent over (lafan_sprint1_s2_id48 was 81 % of a standing still, trunk 22 degrees,
// the knee 32, against 1.5 and 7 with the shipped clips). Measured on the retargeted frame (our joints).
struct FramePosture {
    float trunk = 0.0f;     // hips -> neck, degrees forward of vertical (in the hips' own facing; + forward)
    float knee = 0.0f;      // the straighter knee's bend, degrees (the leg that carries)
};
FramePosture frame_posture(const SkeletonDef& s, const std::vector<glm::vec3>& model_pos);
// The bound of the trunk's lean at a pace (m/s): 14 degrees standing, + 4 a metre a second, 34 at most (clean captures:
// 2 - 8 standing, 6 - 11 walking, 13 - 18 running, 25 - 30 sprinting); 12 degrees back. Standing (under 0.5 m/s) the
// carrying knee bent at most 28 degrees (hands on the knees, a crouch before a jump: out).
float lafan_max_trunk_lean(float speed);
bool lafan_upright(const FramePosture& p, float speed);

// LAFAN1 AS FILLER (2026-12-12, agent "locodata"; docs/animation/locomotion_data.md). Which of the base asset's database ranges
// stay searchable beside LaFAN's: everything but standing locomotion and jumps, and of the standing locomotion the clean
// backbone - the loco_ takes (anim/offline/bandai.h), 100STYLE's Neutral_ and StartStop_ takes - and the generated sprints.
bool lafan_keeps_base_range(uint32_t tags, const std::string& clip);
// The tags or-ed into a LaFAN range: kTagFiller (searched at a cost, motion_db.h) on everything but the jumps (LaFAN's are the
// only standing jumps left in the database).
uint32_t lafan_range_tags(uint32_t tags);

// A quick 64-bit fingerprint of a file's bytes (the cache key: the zip and the base asset). 0 = unreadable.
uint64_t file_fingerprint(const std::string& path);
// Bumped whenever the cook's result would change: part of the cache file's name.
constexpr int kLafanCookVersion = 3;      // (2: walk3 / walk4 out, walk2 s1 in, bent-over and hunched frames out - lafan_upright, 2026-12-12;
                                          //  3: LaFAN as filler - the clean backbone kept, LaFAN's locomotion tagged kTagFiller, 2026-12-12)

}  // namespace vibe::anim::offline
