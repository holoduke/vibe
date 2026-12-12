#pragma once
// THE CLEAN LOCOMOTION BACKBONE (2026-12-12, agent "locodata"; docs/animation/locomotion_data.md): the plain-style walks, walking
// turns and runs of the Bandai Namco Research motion datasets 1 and 2 (BVH, 30 fps), retargeted onto the soldier and
// appended to the shipped asset (assets/character/soldier.qanim) as clips named loco_*.
//
// LICENCE: CC BY-NC 4.0 (both datasets). Vibe is non-commercial; adapted material may be shared non-commercially WITH
// attribution - so, unlike LaFAN1, the cooked clips may be committed and shipped. The attribution is in THIRD_PARTY.md,
// docs/credits.md and every clip's provenance / licence fields. The dataset's name appears only there and in this loader's
// file name; the clips are named by what they are (loco_walk_normal_003, loco_turnl_normal_012, loco_run_normal_041).
//
// Why: LaFAN1 is four-minute free-form takes (stylised walks, bent knees, no tagged starts, stops or plants, and a
// no-derivatives licence). These takes are short, single-purpose and upright: one straight walk, one 90-degree walking
// turn or one run each, many repetitions, in a plain ("normal") style. With LaFAN1 on, its clips are searched
// at a cost bias (kTagFiller, motion_db.h): this set and 100STYLE's Neutral / StartStop are the unarmed backbone.
//
// What the sets do NOT have (measured, tools/anim/mocap_survey.pl): sidesteps (dataset 1's walk-left / walk-right turn the
// body and walk forward), starts and stops (each take is cut from inside a walk; one in 24 begins standing), turns on
// the spot, back-pedals in a plain style (dataset 1's walk-back_normal is a one-second stub; its other styles are
// emotions). Those stay 100STYLE's (Neutral SW / BW / TR, StartStop).
#include "anim/asset.h"
#include "anim/offline/cook.h"
#include "anim/offline/lafan.h"
#include "anim/offline/raw_clip.h"
#include "anim/offline/retarget.h"

namespace vibe::anim::offline {

// The two dataset folders under the root a download unpacks to (<root>/<kBandaiSetDir><n>/data/*.bvh).
inline constexpr const char* kBandaiSetDir = "Bandai-Namco-Research-Motiondataset-";

struct BackboneTake {
    std::string path;           // the file, under the root
    std::string name;           // the clip's name (loco_...)
    uint32_t    tags = 0;
    int         set = 2;        // 1 or 2
    bool        run = false;    // a run: its ground and contacts as the runs'
};
// The takes cooked, from the files present under `root`: dataset 2's walk, walk-turn-left / -right and run in the styles
// "normal" ("active": bouncy, the trunk 10 and the carrying knee 36 degrees against 5 and 24 - measured; elderly, exhausted,
// feminine, masculine and youthful are acted gaits); dataset 1's walk-back in
// "active" and "masculinity" (the only upright back-walks of its emotion styles; "normal" is a stub).
std::vector<BackboneTake> backbone_takes(const std::string& root);
// The clip name of a file name (no directory, no .bvh), "" when the file is not part of the backbone. Exposed for the tests.
std::string backbone_clip_name(const std::string& stem, uint32_t* tags = nullptr, bool* run = nullptr);

// The datasets' skeleton (21 joints, every joint with 6 channels, a still "joint_Root" above the hips, Maya-style axes:
// every bone along its parent's x in the zero pose) made into the shape lafan_calibrate / retarget_bvh work with: the still
// root taken off (the hips become the root, their position channels the body's path) and the joints given the names
// lafan_params maps (UpperLeg_L -> LeftUpLeg, Chest -> Spine1, ...). Fails if the root ever moves or a joint is missing.
bool backbone_normalise(Bvh& b, std::string* why = nullptr);

// Bone map, axes and contact rule: lafan_params with the spine's two joints (Spine, Spine1 = the capture's Chest; our Spine2
// follows Spine1) and LaFAN1's knee unbend (8 degrees: the plain walks' carrying knee was 24 on average).
RetargetParams backbone_params();

// lafan_calibrate on `stand` + `move` played one after the other: the standing pose from `stand` (its stillest frame in the
// first 10 s), the knees' and elbows' hinges from both. Both of one skeleton (one dataset).
bool backbone_calibrate(const Bvh& stand, const Bvh& move, const SkeletonDef& skel, RetargetParams& p, LafanCalibration* rep = nullptr,
                        std::string* why = nullptr);

// How a take passed the posture check: per frame the trunk's lean and the carrying knee (frame_posture), against the
// LaFAN bound (lafan_upright). A take with more than kBackboneMaxBentShare of its frames outside is left out whole.
struct TakePosture {
    float trunk_mean = 0.0f, trunk_p95 = 0.0f, knee_mean = 0.0f, knee_p05 = 0.0f, speed = 0.0f;
    float bent_share = 0.0f;    // frames not upright
};
inline constexpr float kBackboneMaxBentShare = 0.03f;
TakePosture take_posture(const SkeletonDef& skel, const RawClip& c);

// A take that begins standing (its first 0.5 s under 0.5 m/s): the frames up to where it reaches 80 % of its median speed
// (+ 0.3 s) are a start, cut off as a clip of its own tagged kTagTransition. Returns the frame the rest begins at (0 = none).
int start_split(const RawClip& c);

struct BackboneStats {
    int    takes = 0, clips = 0, frames = 0, left_out = 0;
    double seconds = 0.0;
    size_t clip_bytes = 0;
    size_t db_frames_before = 0, db_frames_after = 0;
    LafanCalibration calib[2];
};

// Every backbone take on `skel`: retargeted, checked, joint ranges and contacts as every clip, compressed.
bool cook_backbone_clips(const std::string& root, const SkeletonDef& skel, const CompressParams& cp, std::vector<RawClip>& raw,
                         std::vector<std::vector<uint8_t>>& blobs, BackboneStats& st, const CookLog& log = {}, std::string* why = nullptr);

// `base` (soldier.qanim without loco_ clips) + the backbone -> `out`: the clips appended after the base's (every base clip
// keeps its index), the motion database = the base's ranges as they are + the new ones. Fails if `base` has loco_ clips.
bool build_backbone_asset(const AnimAsset& base, const std::string& root, AnimAsset& out, BackboneStats& st, const CookLog& log = {},
                          std::string* why = nullptr);

constexpr const char* kBackboneLicence =
    "CC BY-NC 4.0 - Bandai-Namco-Research-Motiondataset (Bandai Namco Research Inc.), retargeted to the Vibe soldier; non-commercial use only";

}  // namespace vibe::anim::offline
