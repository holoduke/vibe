// vibe_animcook: builds the soldier's animation asset from motion capture.
//
//   vibe_animcook <100STYLE dir> <soldier_fp.qchar> <out.qanim> [--rate 30] [--no-optimize]
//
// Imports the curated takes (anim/offline/cook.cpp, default_style100_sources), retargets them
// to the soldier, validates every clip, compresses them for the runtime and builds the
// motion-matching database. The raw capture files are not part of the repository: download
// 100STYLE (CC BY 4.0) from https://www.ianxmason.com/100style/.
#include "anim/clip_audit.h"
#include "anim/offline/bandai.h"
#include "anim/offline/beat_loop.h"
#include "anim/offline/bvh.h"
#include "anim/offline/cook.h"
#include "anim/offline/lafan.h"
#include "anim/offline/motion_build.h"
#include "anim/runtime.h"
#include "game/player.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace vibe;

// An action take (--actions, --cmu-actions; 2026-12-08, the clip audit - docs/animation/actions.md "The clip audit"): its
// stance feet pinned and the legs solved (the takes slid 8 - 21 cm/s on average while a foot stood), and - unless the game
// plays it once (clip_audit.h played_once) - its loop seam closed.
static anim::offline::TakeSource action_source(const std::filesystem::path& p) {
    anim::offline::TakeSource t{ p.filename().string(), p.stem().string(), anim::kTagAction, false, true };
    t.close_loop = !anim::audit::played_once(t.name);
    t.despike = true;               // (a joint that flicks for a frame or two and comes back: capture noise)
    t.separate_arms = true;         // (crossed arms: the forearms of a generated take went through each other - look_crossed)
    t.skate.min_speed = 0.25f;      // (a stance: the foot under 25 cm/s - 0.6, made for runs, took a shuffling step for one)
    t.skate.max_height = 0.05f;
    t.climb = t.name == "car_in_high" ? 1 : t.name == "car_out_high" ? -1 : 0;      // (a high cab: raw_clip.h fix_climb)
    return t;
}

// LaFAN1 on top of a cooked asset (2026-12-11; anim/offline/lafan.h, docs/animation/lafan.md):
//   vibe_animcook --lafan <lafan1.zip> <base.qanim> <out.qanim> [--keep-base]
// What the game does by itself at its first start (into cache/anim). The result is for THIS machine only: LaFAN1 is
// CC BY-NC-ND 4.0, and a cooked database made from it may not be shared - never commit or ship <out.qanim>.
static int lafan_main(int argc, char** argv) {
    if (argc < 5) { std::fprintf(stderr, "usage: vibe_animcook --lafan <lafan1.zip> <base.qanim> <out.qanim> [--keep-base]\n"); return 2; }
    bool keep = false;
    for (int i = 5; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--keep-base")) keep = true;
    }
    std::string why;
    anim::AnimAsset base, out;
    if (!base.load(argv[3], &why)) { std::fprintf(stderr, "%s: %s\n", argv[3], why.c_str()); return 1; }
    anim::offline::LafanStats st;
    const auto log = [](const std::string& s) { std::printf("%s\n", s.c_str()); };
    const auto prog = [](float share, const char* w) { std::printf("  %3.0f%% %s\n", double(share) * 100.0, w); std::fflush(stdout); };
    if (!anim::offline::build_lafan_asset(base, argv[2], out, st, prog, log, &why, keep)) { std::fprintf(stderr, "lafan cook failed: %s\n", why.c_str()); return 1; }
    if (!out.save(argv[4], &why)) { std::fprintf(stderr, "%s: %s\n", argv[4], why.c_str()); return 1; }
    std::printf("wrote %s (%.2f MB)\n", argv[4], double(out.serialize().size()) / 1048576.0);
    return 0;
}

// The clean locomotion backbone on top of a cooked asset (2026-12-12; anim/offline/bandai.h, docs/animation/locomotion_data.md):
//   vibe_animcook --backbone <dataset root> <base.qanim> <out.qanim>
// <dataset root> = the "dataset" folder of the Bandai Namco Research motion dataset download (it holds the two sets' folders).
// The result may be committed and shipped (CC BY-NC 4.0, non-commercial, attributed in THIRD_PARTY.md and each clip): it is
// how assets/character/soldier.qanim got its loco_ clips. <base.qanim> must not have them yet.
static int backbone_main(int argc, char** argv) {
    if (argc < 5) { std::fprintf(stderr, "usage: vibe_animcook --backbone <dataset root> <base.qanim> <out.qanim>\n"); return 2; }
    std::string why;
    anim::AnimAsset base, out;
    if (!base.load(argv[3], &why)) { std::fprintf(stderr, "%s: %s\n", argv[3], why.c_str()); return 1; }
    anim::offline::BackboneStats st;
    const auto log = [](const std::string& s) { std::printf("%s\n", s.c_str()); std::fflush(stdout); };
    if (!anim::offline::build_backbone_asset(base, argv[2], out, st, log, &why)) { std::fprintf(stderr, "backbone cook failed: %s\n", why.c_str()); return 1; }
    if (!out.save(argv[4], &why)) { std::fprintf(stderr, "%s: %s\n", argv[4], why.c_str()); return 1; }
    std::printf("wrote %s (%.2f MB)\n", argv[4], double(out.serialize().size()) / 1048576.0);
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--lafan")) return lafan_main(argc, argv);
    if (argc > 1 && !std::strcmp(argv[1], "--backbone")) return backbone_main(argc, argv);
    if (argc < 4) {
        std::fprintf(stderr, "usage: vibe_animcook <100STYLE dir> <soldier_fp.qchar> <out.qanim> [--cmu <dir of CMU .bvh>] [--actions <dir of action .bvh>] [--cmu-actions <dir>] [--loco <dir of locomotion .bvh>] [--dance <dir>] [--loops <dir>] [--no-reversed] [--rate HZ] [--no-optimize]\n");
        return 2;
    }
    const std::string dir = argv[1], qchar = argv[2], out = argv[3];
    anim::offline::RetargetParams rp = anim::offline::style100_params();
    anim::offline::CompressParams cp;
    std::string cmu_dir, act_dir, cmu_act_dir, loco_dir, dance_dir, loops_dir;
    bool reversed = true;
    for (int i = 4; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--rate") && i + 1 < argc) rp.out_rate = float(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--no-optimize")) cp.optimize = false;
        else if (!std::strcmp(argv[i], "--no-limits")) cp.limit_joints = false;      // (the human joint ranges left out: to compare)
        else if (!std::strcmp(argv[i], "--cmu") && i + 1 < argc) cmu_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--actions") && i + 1 < argc) act_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--cmu-actions") && i + 1 < argc) cmu_act_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--loco") && i + 1 < argc) loco_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--dance") && i + 1 < argc) dance_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--loops") && i + 1 < argc) loops_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--no-reversed")) reversed = false;
        else { std::fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    std::string why;
    anim::SkeletonDef skel;
    if (!anim::load_qchar_skeleton(qchar.c_str(), skel, &why)) { std::fprintf(stderr, "%s: %s\n", qchar.c_str(), why.c_str()); return 1; }
    // Metres: the same scale the engine gives the mesh (eyes at game::Player::kBodyEyeHeight; the
    // player's own smaller soldier is that times kBodyScale, done by its model matrix - no cook of its own).
    const float stand_eye = game::Player::kBodyEyeHeight;
    anim::scale_skeleton(skel, anim::eye_height_scale(skel, stand_eye));
    std::printf("rig: %d joints, scale %.4f, id %016llx\n", skel.size(), skel.scale, static_cast<unsigned long long>(skel.rig_id()));

    anim::AnimAsset asset;
    anim::offline::CookedClips cooked;
    const auto log = [](const std::string& s) { std::printf("%s\n", s.c_str()); };
    // ("-" as the 100STYLE dir: no capture set - a small asset of the other sets alone, e.g. MotionBricks' own target
    //  clips, assets/character/mbricks_targets.qanim: docs/animation/motionbricks.md section 6c)
    if (dir == "-") {
        asset.skeleton = skel;
        asset.runtime_format = anim::runtime_format_name();
        if (!anim::offline::build_runtime_skeleton(skel, asset.skeleton_blob, &why)) { std::fprintf(stderr, "skeleton: %s\n", why.c_str()); return 1; }
    } else if (!anim::offline::cook_style100(dir, skel, anim::offline::default_style100_sources(), rp, cp, asset, cooked, log, &why)) {
        std::fprintf(stderr, "cook failed: %s\n", why.c_str());
        return 1;
    }
    if (!cmu_dir.empty()) {
        anim::offline::RetargetParams crp = anim::offline::cmu_params();
        crp.out_rate = rp.out_rate;
        if (!anim::offline::cook_takes(cmu_dir, anim::offline::default_cmu_sources(reversed), skel, crp, cp, "CMU Graphics Lab Motion Capture Database",
                                       "free to use and to include in products (mocap.cs.cmu.edu; created with funding from NSF EIA-0196217)",
                                       asset, cooked, log, &why)) {
            std::fprintf(stderr, "cook failed: %s\n", why.c_str());
            return 1;
        }
    }
    // Actions: every .bvh in the directory is a clip of its file's name (sit_down.bvh -> "sit_down"),
    // tagged kTagAction - played by name, never found by the locomotion search. (SMPL-H motions:
    // docs/animation/actions.md.)
    if (!act_dir.empty()) {
        std::vector<anim::offline::TakeSource> acts;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(act_dir, ec)) {
            if (!e.is_regular_file() || e.path().extension() != ".bvh") continue;
            acts.push_back(action_source(e.path()));
        }
        std::sort(acts.begin(), acts.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        anim::offline::RetargetParams arp = anim::offline::smplh_params();
        arp.out_rate = rp.out_rate;
        if (!anim::offline::cook_takes(act_dir, acts, skel, arp, cp, "Tencent HY-Motion 1.0 (text to motion), generated locally",
                                       "Tencent HY-Motion 1.0 Community License (territory-limited: see License.txt of the model)",
                                       asset, cooked, log, &why)) {
            std::fprintf(stderr, "cook failed: %s\n", why.c_str());
            return 1;
        }
    }
    // Locomotion from text to motion (2026-12-01): every .bvh in the directory is a clip of its file's
    // name, tagged for the locomotion search (kTagLocomotion | kTagShortTake) - the sprints, starts,
    // stops, pivots and turns at speed that no capture set here has (the CMU runs top out at 4 m/s).
    // Chosen takes live in C:/Users/gillis/dev/mocap/hy_loco (docs/animation/actions.md).
    if (!loco_dir.empty()) {
        std::vector<anim::offline::TakeSource> takes;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(loco_dir, ec)) {
            if (!e.is_regular_file() || e.path().extension() != ".bvh") continue;
            const std::string stem = e.path().stem().string();
            const bool transition = stem.find("start") != std::string::npos || stem.find("stop") != std::string::npos ||
                                    stem.find("pivot") != std::string::npos || stem.find("turn") != std::string::npos;
            takes.push_back({ e.path().filename().string(), "hy_" + e.path().stem().string(), anim::kTagLocomotion | anim::kTagShortTake | (transition ? uint32_t(anim::kTagTransition) : 0u), false, true });   // (clean_skate: the generated feet slide)
        }
        // (2026-12-03) STRETCHED TAKES: <loco dir>/stretch.txt, lines "<file under the loco dir> <scale>" - the
        // take cooked with its steps `scale` times as long at its own cadence (stretch_stride, raw_clip.h), named
        // hy_<stem>_x<scale x 100>. The files sit in a sub-directory (stretch/) so they are not also cooked as
        // they are: the aimed sidestep (generated at 1.2 - 1.4 m/s, needed at 1.8).
        {
            std::ifstream sf(loco_dir + "/stretch.txt");
            std::string file;
            float scale = 1.0f;
            while (sf >> file >> scale) {
                if (file.empty() || file[0] == '#' || scale <= 0.0f) continue;
                const std::string stem = std::filesystem::path(file).stem().string();
                anim::offline::TakeSource t{ file, "hy_" + stem + "_x" + std::to_string(int(std::lround(scale * 100.0f))), anim::kTagLocomotion | anim::kTagShortTake, false, true };
                t.stride_scale = scale;
                takes.push_back(t);
            }
        }
        std::sort(takes.begin(), takes.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        anim::offline::RetargetParams lrp = anim::offline::smplh_params();
        lrp.out_rate = rp.out_rate;
        // (feet at a run and a sprint: the CMU runs' contact rule - the default one, made for walking,
        //  found a planted foot in 10 - 16 % of a generated sprint's frames)
        lrp.contact = anim::offline::cmu_params().contact;
        if (!anim::offline::cook_takes(loco_dir, takes, skel, lrp, cp, "Tencent HY-Motion 1.0 (text to motion), generated locally",
                                       "Tencent HY-Motion 1.0 Community License (territory-limited: see License.txt of the model)",
                                       asset, cooked, log, &why)) {
            std::fprintf(stderr, "cook failed: %s\n", why.c_str());
            return 1;
        }
    }
    // Actions from the CMU database (2026-11-29): every .bvh in the directory, named by its file
    // (st_laugh.bvh -> "st_laugh"), retargeted as the CMU runs are. Real capture of everyday
    // things - drinking, laughing, waving, sweeping, washing a window - where the text-to-motion
    // generator cannot run (it needs the whole video card). docs/animation/actions.md.
    if (!cmu_act_dir.empty()) {
        std::vector<anim::offline::TakeSource> acts;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(cmu_act_dir, ec)) {
            if (!e.is_regular_file() || e.path().extension() != ".bvh") continue;
            acts.push_back(action_source(e.path()));
        }
        std::sort(acts.begin(), acts.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        anim::offline::RetargetParams arp = anim::offline::cmu_params();
        arp.out_rate = rp.out_rate;
        if (!anim::offline::cook_takes(cmu_act_dir, acts, skel, arp, cp, "CMU Graphics Lab Motion Capture Database",
                                       "free to use and to include in products (mocap.cs.cmu.edu; created with funding from NSF EIA-0196217)",
                                       asset, cooked, log, &why)) {
            std::fprintf(stderr, "cook failed: %s\n", why.c_str());
            return 1;
        }
    }
    // LOOPS (2026-12-07; the beach bar's evening - anim/offline/beat_loop.h, docs/animation/actions.md "Dancing").
    // --dance <dir>: every .bvh is a dance, cooked as "dance_<file name>": a whole number of beats of the take,
    //   resampled to 120 beats a minute (one beat = 0.5 s of clip), the seam closed, the hips' low point on
    //   frame 0, the feet on the floor. The game plays it at clip time = beats x 0.5, so it keeps any track's beat.
    // --loops <dir>: every .bvh is a loop of 3 .. 7 s at its own pace, named by its file (the talkers).
    // Both after every other set, so the clips cooked before keep their places.
    for (int pass = 0; pass < 2; ++pass) {
        const std::string& ldir = pass == 0 ? dance_dir : loops_dir;
        if (ldir.empty()) continue;
        std::vector<std::filesystem::path> files;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(ldir, ec))
            if (e.is_regular_file() && e.path().extension() == ".bvh") files.push_back(e.path());
        std::sort(files.begin(), files.end());
        anim::offline::RetargetParams arp = anim::offline::smplh_params();
        arp.out_rate = rp.out_rate;
        anim::offline::LoopParams lp;
        lp.beat = pass == 0;
        int added = 0;
        for (const auto& fp : files) {
            anim::offline::Bvh bvh;
            if (!anim::offline::load_bvh(fp.string(), bvh, &why)) { std::fprintf(stderr, "%s: %s\n", fp.string().c_str(), why.c_str()); return 1; }
            anim::offline::RawClip raw, clip;
            if (!anim::offline::retarget_bvh(bvh, 0, bvh.frames, skel, arp, raw, &why)) { std::fprintf(stderr, "%s: %s\n", fp.string().c_str(), why.c_str()); return 1; }
            anim::offline::LoopReport lr;
            if (!anim::offline::make_loop(skel, raw, lp, clip, lr, &why)) { std::fprintf(stderr, "%s: %s\n", fp.string().c_str(), why.c_str()); return 1; }
            if (cp.limit_joints) { anim::offline::spread_pops(skel, clip); anim::offline::limit_joints(skel, clip); }      // (pops eased, human joint ranges: raw_clip.h; frame 0 and the last stay one pose)
            clip.info.name = (pass == 0 ? "dance_" : "") + fp.stem().string();
            clip.info.tags = anim::kTagAction;
            char prov[160];
            std::snprintf(prov, sizeof(prov), " %s (%s: %.1f beats a minute, %d beats from %.2f s)", fp.filename().string().c_str(),
                          pass == 0 ? "a dance loop" : "a loop", double(lr.bpm), lr.beats, double(lr.first_s));
            clip.info.provenance = "Tencent HY-Motion 1.0 (text to motion), generated locally" + std::string(prov);
            clip.info.licence = "Tencent HY-Motion 1.0 Community License (territory-limited: see License.txt of the model)";
            const anim::offline::ClipReport rep = anim::offline::validate_clip(skel, clip);
            if (!rep.ok) { std::fprintf(stderr, "%s: %s\n", clip.info.name.c_str(), rep.errors.c_str()); return 1; }
            std::vector<uint8_t> blob;
            if (!anim::offline::build_runtime_clip(skel, clip, cp, blob, &why)) { std::fprintf(stderr, "%s: %s\n", clip.info.name.c_str(), why.c_str()); return 1; }
            std::printf("%-20s %5.1f bpm (%.2f) %d beats from %5.2f s (%4.2f s)  seam %4.1f cm  bob %4.1f cm  lean %5.1f deg  wander %4.1f cm  floor %+4.1f cm  pinned %2d  slide %4.1f cm/s  contact %2.0f%%/%2.0f%%%s%s\n",
                        clip.info.name.c_str(), double(lr.bpm), double(lr.beat_strength), lr.beats, double(lr.first_s), double(lr.length_s), double(lr.seam_cm),
                        double(lr.bob_cm), double(lr.lean_deg), double(lr.wander_cm), double(lr.floor_cm), lr.pinned, double(lr.slide_cms),
                        100.0 * rep.contact_left, 100.0 * rep.contact_right, rep.warnings.empty() ? "" : "  WARN: ", rep.warnings.c_str());
            asset.clips.push_back(clip.info);
            asset.clip_blobs.push_back(std::move(blob));
            cooked.raw.push_back(std::move(clip));
            cooked.reports.push_back(rep);
            ++added;
        }
        std::printf("added %d loops from %s\n", added, ldir.c_str());
    }
    // (VIBE_COOK_LEAN=1: every action clip's mean trunk lean - the "hunched from behind" check)
    if (std::getenv("VIBE_COOK_LEAN"))
        for (const auto& c : cooked.raw)
            if (c.info.tags & anim::kTagAction) std::printf("lean %-22s %5.1f deg\n", c.info.name.c_str(), double(anim::offline::trunk_lean_deg(skel, c)));
    size_t clip_bytes = 0, frames = 0;
    for (const auto& b : asset.clip_blobs) clip_bytes += b.size();
    for (const auto& c : cooked.raw) frames += size_t(c.frames);
    std::printf("clips: %zu, %zu frames, %.2f MB compressed (%.1f bytes per frame)\n", asset.clips.size(), frames,
                double(clip_bytes) / 1048576.0, double(clip_bytes) / double(frames));

    if (!anim::offline::build_motion_database(skel, cooked.raw, anim::offline::MotionBuildParams{}, asset.motion_blob, log, &why)) {
        std::fprintf(stderr, "motion database failed: %s\n", why.c_str());
        return 1;
    }
    if (!asset.save(out.c_str(), &why)) { std::fprintf(stderr, "%s: %s\n", out.c_str(), why.c_str()); return 1; }
    std::printf("wrote %s (%.2f MB)\n", out.c_str(), double(asset.serialize().size()) / 1048576.0);
    return 0;
}
