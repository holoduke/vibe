# The clean locomotion backbone (2026-12-12, agent "locodata")

LaFAN1 (docs/animation/lafan.md) made the player's locomotion: four-minute free-form takes, stylised walks, bent knees, no
tagged starts, stops or plants, and a no-derivatives licence (nothing cooked from it may be committed or shipped). Now the
**backbone** of standing, unarmed locomotion is clean, short, single-purpose capture, and LaFAN1 is **variety filler**:

| what | from | clips | in the repository |
|---|---|---|---|
| plain straight walks (1.1 - 1.3 m/s), 90-degree walking turns, runs (2.7 - 3.6 m/s), back-walks | Bandai-Namco-Research-Motiondataset 1 and 2 (CC BY-NC 4.0) | `loco_*` in `assets/character/soldier.qanim` | yes (attributed) |
| standing, sidesteps, back-pedals, starts, stops, turns on the spot | 100STYLE "Neutral" and "StartStop" (CC BY 4.0) | `Neutral_*`, `StartStop_*` (were there) | yes |
| fast back-pedal, sideways run, sprint pieces, jumps, aimed takes, the rest | LaFAN1 (filler, `kTagFiller`), generated sprints (`hy_sprint*`) | `lafan_*` (cooked on the player's machine) | no |

## Licences

- **Bandai-Namco-Research-Motiondataset** (https://github.com/BandaiNamcoResearchInc/Bandai-Namco-Research-Motiondataset,
  Bandai Namco Research Inc.): both sets **CC BY-NC 4.0**. Adapted material may be shared for non-commercial purposes with
  attribution and the changes stated. Vibe is non-commercial, so the cooked clips ARE committed and shipped, in
  `soldier.qanim`. Attribution: `THIRD_PARTY.md`, `docs/credits.md`, `README.md` (Credits), a release's `CREDITS.txt`
  (`tools/release/stage.sh`), and every clip's `provenance` (source file and frames) and `licence` fields. The raw BVH files are
  not in the repository (download: the repository above, `dataset/`; 300 MB).
- The dataset's and the lab's names appear only in that licence / attribution text and in the loader's file name
  (`src/anim/offline/bandai.{h,cpp}`). Clips are named by what they are: `loco_walk_normal_007`, `loco_turnl_normal_012`,
  `loco_run_normal_041`, `loco_back_masculinity_001`, `loco_walk_normal_001_start`.
- LaFAN1 is unchanged: CC BY-NC-ND 4.0, cooked only on the player's machine (lafan.md). Its cook version is 3 now (below).

## The survey (tools/anim/mocap_survey.pl, the hips' path of every take; 30 fps everywhere)

Skeleton (both sets, one per set): 21 joints under a still `joint_Root`, six channels on every joint, centimetres, Y up; the
zero pose has every bone along its parent's x (as LaFAN1: a calibration pose is needed). Thigh 39 cm, shin 41.

| set | content | styles | takes | seconds each | speed (median of takes) | direction / shape |
|---|---|---|---:|---:|---|---|
| 2 | walk | normal 24, active 32, masculine 25, youthful 27, feminine 27, exhausted 23, elderly 17 | 175 | 7 - 10 | normal 1.06 - 1.27, active 1.39 - 1.60, elderly 0.65 - 0.91 | forward, straight (net turn within 20 degrees); 1 of 24 normal begins standing; no stops |
| 2 | walk-turn-left / -right | 30 - 41 per style and side | 451 | 3 - 7 | normal 1.0 - 1.15, active 1.4 | a 90-degree turn while walking; 3 normal takes per side turn 180 - 230 (a turn-around) |
| 2 | run | normal 52, active 59, others 28 - 47 | 317 | 2.3 - 3.8 | normal 2.5 - 3.8, active 3.1 - 3.8, elderly 1.2 - 1.9 | forward, straight, already running at the start |
| 2 | wave / raise a hand or both | all | 1959 | 1.5 - 7 | standing | not locomotion |
| 1 | walk, walk-back, walk-left, walk-right, run, dash | 15 emotion styles (angry, childish, a thug, giant, musical, proud, sad, tired, old, not-confident, feminine, happy, masculinity, active, normal) | 105 | 1 - 16 | walk 0.4 - 1.9, back 0.5 - 1.1, run 1.6 - 3.3, dash 2.5 - 4.4 | walk-left / -right turn the body and walk FORWARD (52 - 100 % of the moving frames ahead of the facing) - no sidesteps; every "normal" locomotion take but one walk is a 1-second stub |
| 1 | bow, wave, call, guide, punch, kick, slash, dance | | 70 | | | not locomotion |

Not in either set: sidesteps, starts and stops (except one), turns on the spot, a plain back-pedal. Those stay 100STYLE's.

Excluded as stylised (measured on the retarget with `frame_posture`, the same check as `lafan_upright`; `vibe_animgait clips`):
set 2's "active" (bouncy: trunk 10 - 11 degrees, carrying knee 35 against "normal"'s 5 and 24 before the unbend), elderly,
exhausted, feminine, masculine, youthful (acted gaits); every set-1 style but the back-walks of "active" and "masculinity"
(trunk 2 - 5, upright). A take with more than 3 % of its frames outside `lafan_upright` is left out whole (`kBackboneMaxBentShare`):
29 of the 52 normal runs (trunk over the bound while they speed up) and 3 turn-arounds.

## The cook (`src/anim/offline/bandai.{h,cpp}`, `vibe_animcook --backbone`)

    vibe_animcook --backbone <download>/dataset assets/character/soldier.qanim <out.qanim>

(`<base>` must not have `loco_` clips yet - the shipped one before 2026-12-12; the result is today's `soldier.qanim`.)

1. `backbone_takes`: the files by name (`backbone_clip_name`): set 2 walk, walk-turn-left / -right, run in "normal"; set 1
   walk-back in "active" / "masculinity". Tags: walks `kTagLocomotion`; turns + `kTagTransition` (a steady straight request
   never plays one); runs + `kTagShortTake` (2 - 3 s takes: continued at their last pace).
2. `backbone_normalise`: the still `joint_Root` taken off (the hips become the root - `bvh_fk` reads position channels only on
   the root), the joints renamed to the names `lafan_params` maps (Chest -> Spine1; our Spine2 follows Spine1).
3. Calibration per set (`backbone_calibrate` = `lafan_calibrate` on a standing take's first 0.4 s followed by a walk: the
   standing pose is our rest, the knees' and elbows' hinges from the walk; 93 - 100 % of each bend about one axis). Only the
   first 0.4 s: the stillest frame of a whole gesture take had the arms up and the trunk leaning back - every walk then leaned
   1.7 degrees further forward.
4. Retarget as LaFAN1 (legs scaled to ours, the ground at the lower ankle's 30th percentile - runs 6th, the runs' contact rule),
   with LaFAN1's knee unbend of 8 degrees (the plain walk's carrying knee 24 degrees on average, 17 after; 100STYLE's 10).
5. `start_split`: a take whose first 0.5 s is under 0.5 m/s gets its start cut into `<name>_start` (`kTagTransition`).
6. Joint ranges, pops, strict contacts, the posture check (`take_posture`), validation, compression.
7. `build_backbone_asset` -> `append_to_asset` (motion_build.h; the code was build_lafan_asset's own): clips appended after the
   base's, every base clip keeps its index; the database = the base's ranges + the new ones.

Result: 147 takes -> 116 clips (32 left out), 19 119 frames = **10.6 minutes**, 3.7 MB compressed; database 121 838 ->
140 957 frames; soldier.qanim 37.2 -> 43.7 MiB; a player's LaFAN1 cache file 48.2 -> 61.1 MiB. The cook takes 0.7 s.

| kind | clips | minutes | m/s | trunk mean | knee mean | stance slide cm/s |
|---|---:|---:|---:|---:|---:|---:|
| loco_walk (normal, + 1 start) | 25 | 3.4 | 1.25 | 5.2 | 17.4 | 14.9 |
| loco_turnl / turnr (normal) | 66 | 5.8 | 0.91 | 6.0 | 16.8 | 15.1 |
| loco_run (normal) | 23 | 1.2 | 2.97 | 14.4 | 29.0 | (flight) |
| loco_back | 2 | 0.2 | 1.21 | 3.4 | 13.8 | 17.1 |
| for comparison: Neutral_FW | 1 | 2.0 | | 4.9 | 9.9 | 10.0 |
| lafan_walk1 / walk2 | 103 | 10.2 | | 7.4 / 2.2 | 20.2 / 13.2 | 9.9 / 16.7 |
| lafan_run1 / run2 | 96 | 4.5 | | 8.7 / 7.1 | 28.2 / 25.9 | (flight) |

(`vibe_animgait clips <asset> <prefix>`: per clip and per kind; "stance slide" = the slower ankle's ground speed while the root
moves over 0.5 m/s - the capture's own slide before the game's foot locking; meaningless for runs, which fly.)

## LaFAN1 as filler (cook version 3)

- `build_lafan_asset` keeps the backbone searchable (`lafan_keeps_base_range`: `loco_*`, `Neutral_*`, `StartStop_*`, the
  generated sprints; as before crouch, actions, seats, talk) - the other shipped standing locomotion (Rushed, CMU runs) and the
  standing jumps are still replaced by LaFAN1's.
- Every LaFAN1 range but the jumps gets the new tag **`kTagFiller`** (`lafan_range_tags`; types.h).
- **The filler's cost**: `MotionQuery::filler_cost` (default `kDefaultFillerCost` = 1.0, motion_db.h) is added to every frame
  of a `kTagFiller` range in `search`, `cost` and `search_reference` (the block skip adds it too, so the fast search still
  equals the reference). The matcher is unchanged: its current-frame cost (`db.cost`) carries the same bias.
  Chosen by measurement (`vibe_animgait player`, held 6 s per case): at 0 - 0.5 the plain walk and run are already the
  backbone's, the aimed back-walk is LaFAN's `aiming2` (head 54 degrees down, knee 27); at 1.0 the aimed back-walk is
  `loco_back` (head 26, knee 8); at 1.5 - 2 the aimed walk goes to `loco_walk` too, but the fast back-pedal (4 m/s, only LaFAN has
  one) starts flipping between two mirrored LaFAN pieces 1.8 times a second. Above 100 even the aimed strafe takes Neutral_SW
  (played 1.4 times its pace: knee 32, the hips swaying 7.5 cm).
- Without LaFAN1 (no zip, `VIBE_NO_LAFAN=1`) nothing is filler: the shipped database is the base's own plus the backbone.

## Measured (before = shipped soldier.qanim + LaFAN1 cook v2; after = new soldier.qanim + LaFAN1 cook v3)

Offline, `vibe_animgait player <asset>` (the real controller held 6 s on one input; slide / hips / rates by
`anim/gait_metrics.h`, the lab's definitions; knee = the carrying knee):

| case | before: clip, trunk / knee, switches / flips a second | after |
|---|---|---|
| idle | lafan_sprint1_s4_id15, 2.2 / 10.1, 0.33 / 0 | Neutral_ID, 1.5 / 7.2, 0.50 / 0 |
| walk 1.6 m/s | lafan_walk1_s5_p02, 4.2 / 16.1, 1.84 / 1.84 | loco_walk_normal_007, 4.1 / 18.8, 1.00 / 0 |
| run 4 m/s | lafan_run2_s1_p11, 8.8 / 32.8, 2.51 / 2.51 | loco_run_normal_014 / 005 / 028, 8.8 / 25.4, 1.34 / 0.67 |
| backpedal 4 m/s | lafan_run1_s2_p27, 4.4 / 39.2, 2.01 / 0 | lafan_run1_s2_p20 (filler), 4.3 / 28.2, 1.84 / 0 |
| aimed walk 1.8 | lafan_walk1_s1_p08, 3.3 / 16.3, 0.84 / 0.50 | the same 90 % + loco_walk 9 %, 3.2 / 16.6, 0.67 / 0.17 |
| aimed strafe 1.8 | lafan_run2_s1_p45, 1.1 / 38.3, 2.34 / 0 | unchanged (2.51 / 0) |
| aimed back 1.8 | lafan_aiming2_s2_p24, 2.8 / 26.0 (head 54 down), 0.67 / 0 | loco_back_masculinity_001, 2.6 / 8.1 (head 26), 2.51 / 2.51 (its own mirror) |

Planted slide (gait_metrics) is 2 - 5 cm/s in every case before and after (the foot lock). Pictures:
`build/trshot/locodata_before_<case>.png`, `locodata_after_<case>.png` (stick figures, side and front, three moments).

In the game (`bash tools/anim/animlab.sh <shot> all BUILD=<name>`, docs/animation/animlab.md; before = main 109e5641's
`animlab_v2.csv`, after = `build/trshot/locodata_lab.csv`), switches / flips a second:

| scenario | before | after | also |
|---|---|---|---|
| walk (1.78 m/s) | 2.34 / 2.01 | 1.50 / 1.00 | plays a plain run slowed (lafan_run2 before): no plain walk that fast |
| run | 3.01 / 2.67 | 1.67 / 1.00 | |
| start_stop | 2.60 / 1.27 | 2.00 / 1.33 | ends standing in Neutral_ID (was lafan_sprint1_s4_id15) |
| turn90 / turn180 | 3.70 / 2.16, 3.69 / 2.24 | 2.57 / 1.34, 2.90 / 1.45 | |
| strafe | 3.31 / 2.20, slide 39 cm/s, hips 31 cm | 2.40 / 1.10, slide 46, hips 29 | the sidestep gap stays |
| backpedal | 1.58 / 0.86 | 1.86 / 0.29 | |
| aim_walk | 2.55 / 0.73 | 2.82 / 1.36 | worse |
| ramp10 / ramp20 | slide 2.0 / 12.2 | 11.3 / 14.2 | worse on the 10-degree ramp |

## Open

- No plain walk faster than 1.3 m/s: the lab's 1.78 m/s walk plays a plain run slowed. The set's "active" walks (1.6 m/s)
  were left out as bouncy; a faster plain walk is a gap (or the stride stretch, raw_clip.h stretch_stride, on the plain walks).
- The aimed back-walk now alternates its one clip with its mirror every step (2.5 flips a second), and the lab's aim_walk
  and 10-degree ramp got worse - not dug into (matcher costs / mirror flips are the "gait2" agent's).

- Strafing (aimed, 1.8 m/s) still plays LaFAN's sideways run piece: the only clean sidestep is 100STYLE's Neutral_SW (1.3 m/s),
  far from the request; no set here has another. A plain sidestep capture is the gap.
- Fast back-pedal (3 - 4 m/s): LaFAN only (the reversed CMU runs left with LaFAN1 in 2026-12-11).
- Runs: 23 plain runs, 2.7 - 3.6 m/s, all straight; turns while running and stops from a run are LaFAN's / 100STYLE's.
- MotionBricks' target list (`mbricks_planner.cpp`, prefixes `Neutral_ / Crouched_ / cmu_ / hy_`, + `lafan_`) does not know
  `loco_` yet (another agent's file).
- Sets 1 / 2 hold more clean material not cooked: set 2 "normal" waves and hand raises (standing gestures, for NPCs), set 1's
  gestures in "normal".
