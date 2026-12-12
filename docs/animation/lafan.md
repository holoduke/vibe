# LaFAN1 as the base of everybody's locomotion (2026-12-11, agent "lafan")

> (2026-12-12, agent "locodata") No longer the base of the unarmed locomotion: a clean backbone (plain walks, turns, runs and
> back-walks in soldier.qanim as `loco_*`, with 100STYLE's Neutral / StartStop) is, and LaFAN1's locomotion is searched as
> filler at a cost (`kTagFiller`, cook version 3). See docs/animation/locomotion_data.md. The rest of this page still holds.

The owner's decision: the LaFAN1 dataset (Ubisoft La Forge; 77 BVH takes, 30 fps, 5 performers: walking, running,
sprinting, jumping, aiming, obstacles, dancing, fighting, falling) is the BASE of the motion-matching database for the
player and the NPCs - walking, strafing, starts, stops, turns, jumps, aimed walking - and of the aim's upper body.
MotionBricks stays on top for the player where it already rules (vault, landings, stairs, sitting); the old clips stay
where LaFAN1 has nothing (crouching, sitting, talk, actions, the grip layer).

## Licence: why nothing cooked from it is in the repository or a release

LaFAN1 is **CC BY-NC-ND 4.0**. Vibe is non-commercial, so the NC part is met. The ND part: the licence grants the right
to "produce and reproduce, but not Share, Adapted Material for NonCommercial purposes" (section 2(a)(1)(B)). A database
retargeted to our skeleton is Adapted Material, so we may make it but not hand it to anybody. Therefore:

- **The repository** holds only code: `tools/anim/lafan_fetch.sh`, `src/anim/offline/lafan.{h,cpp}`,
  `src/engine/vk_engine/player/lafan_prep.{h,cpp}`. `assets/lafan/` is git-ignored. Never commit a `soldier_lafan_*.qanim`.
- **A release** ships `assets/lafan/lafan1.zip` UNMODIFIED (the licence allows sharing the material as it is, with
  attribution and the licence), with `license.txt` and `NOTICE.txt`, and a `CREDITS.txt` at the top
  (`tools/release/stage.sh`). When the staging tree has no zip, the release has none and the game downloads it.
- **The player's machine** does the retarget and the cook - the game itself at its first start, into
  `cache/anim/soldier_lafan_v<cook version>_<key>.qanim`. That file never leaves the machine.
- Credit (docs/credits.md, CREDITS.txt, NOTICE.txt): "LaFAN1 dataset (Ubisoft La Forge), CC BY-NC-ND 4.0, used
  unmodified; adapted locally at run time."

## What the game does at a start (player/lafan_prep.h)

1. `lafan_prep::begin` (right after the loading screen starts, `vk_engine.cpp init`) starts a thread:
   - `assets/lafan/lafan1.zip` there with the published size: used as it is. Missing: downloaded from the dataset's own
     GitHub repository at a pinned commit (`media.githubusercontent.com/.../94084601.../lafan1/lafan1.zip`, WinHTTP),
     checked against its SHA-256 (`ea9180...a977`), put in place, with `license.txt` and `NOTICE.txt` beside it.
   - The cache key: a 64-bit fingerprint of the zip and of the shipped `soldier.qanim` (`file_fingerprint`), with the
     cook's version (`kLafanCookVersion`). A cooked file of that key is there: done. Otherwise the cook runs
     (`build_lafan_asset`, all cores) and writes the file; older `soldier_lafan_*` files are deleted.
2. `init_player_body` asks `lafan_prep::asset_for_start()`: it waits for the cook with "Preparing animations: ...
   (NN %)" on the loading screen; a download is waited for at most 60 s - longer, the game starts on the shipped
   database and the download and the cook (2 threads, below normal priority) finish behind the game for the next start.
3. No network, a bad download, a failed cook: one `[lafan]` log line, the shipped database, a new try at the next start.

Hooks: `VIBE_NO_LAFAN=1` (none of it: the shipped database), `VIBE_NO_LAFAN_FETCH=1` (no download), `VIBE_CACHE_DIR`
(as for every cache: a first start can be tested in an empty folder). By hand: `vibe_animcook --lafan
assets/lafan/lafan1.zip assets/character/soldier.qanim <out.qanim> [--keep-base]`, and `bash tools/anim/lafan_fetch.sh`.

## The retarget (src/anim/offline/lafan.cpp)

- LaFAN1's BVH skeleton (22 joints, centimetres, Y up) has a zero pose that is no pose: every bone lies along its
  parent's x. The usual "rest = the file's zero pose" (100STYLE, CMU: a T pose) cannot be used, so `RetargetParams` got
  `calib` - per capture joint, the world rotation that counts as "our rest" - and `lafan_calibrate` makes it:
  - the standing frame: the frame of `walk1_subject1` (it begins standing) where the hips move least;
  - its facing taken off (the hip line turned onto the character's left);
  - hips, spine, neck, head, collarbones, feet, toes: the standing pose IS our rest (no direction fix: the collarbone
    keeps our modelled rest - matching it by direction shrugged the CMU shoulders, see retarget.cpp);
  - thighs, shins, upper arms, forearms: aimed exactly along our rest bones, and turned about the bone so that the
    knee's / the elbow's hinge (the mean axis of the capture's own knee and elbow bends over the whole take) is our
    knee's (bending back) and elbow's (bending forward) - no knee or elbow flips by construction;
  - the hands keep the standing pose's wrist against the forearm.
- Legs scaled to ours (thigh + shin), the ground at a low share of the lower ankle's heights, root = the hips' path
  on the ground smoothed, facing = the calibrated hips' (retarget_bvh as for every source).
- Takes (`lafan_takes`): walk1 (s1, s5), walk2 (s1, s3), run1 s2, run2 s1, sprint1 (s2, s4),
  jumps1 (s1, s2), aiming1 s1, aiming2 s2 - one or two performers of each script (the five did the same script, and
  each take is about four minutes).
- Each take is cut into pieces (`cut_take`): standing still (root under 0.18 m/s and hardly turning for 0.8 s or
  more: tagged idle) and moving; frames with the hips under 80 % of standing (crouching, kneeling, lying, getting up)
  are left out with 0.3 s round them, and so are frames bent over or walking hunched (`lafan_upright`, below: "Posture"). Jumps are cooked whole (kTagJump: the database finds the flights). The aimed
  takes carry `kTagArmed` (new): the animator excludes them unless the character aims a long gun. Then as every clip:
  pops eased, human joint ranges, strict contacts, validation, ozz compression.
- Names: `lafan_<take>_s<subject>_p<NN>` (moving), `_id<NN>` (standing), `lafan_jumps1_s1`, `lafan_aim_stand`.

## The database

`build_lafan_asset`: the shipped asset's clips all stay with their indices (actions, seats, talk, the crouch, the
generated takes); LaFAN's clips are appended. The motion database is rebuilt from the shipped one's own features
(de-normalised, `raw_features`) plus LaFAN's: the shipped STANDING locomotion and jump ranges (100STYLE Neutral /
Rushed / StartStop, CMU runs, generated runs, two-foot jumps) are left out - LaFAN replaces them; crouched locomotion
and every action range stay. (`--keep-base` keeps them searchable too, for a comparison.)

## The aim

(See "Measured" below.) `CharacterAnimator::aim_data_layer`: aiming a long gun, the upper body is put in the pose of
`lafan_aim_stand` - the longest stretch of aiming1_subject1 where the performer stands still with both hands up in front
(the support hand 25 cm or more ahead of the chest), up to 2.5 s, played as a loop - before `arms()` fits the hands to
the grips as before. Spine in the root's frame with the capture's gun line (trigger hand to support hand) turned onto
the facing (a shooter's chest is bladed against the gun); collarbones, upper arms, forearms against the chest as
captured. Not the spine in first person. `VIBE_ANIM_TUNE=aim_data=0` switches it off.

## Measured (2026-12-11, RTX 4080 + 16-thread Ryzen, other agents building at the same time)

- **The cook at the first start**: 1.0 s (14 takes read and parsed on 8 threads 1.3 s of thread time, retarget + cut +
  compression 0.7 s, database 0.1 s), on its own thread while the loading screen goes on - it was done 20 s before
  `init_player_body` asked for it, so the start was not longer at all. A later start: the cache file is loaded instead
  of soldier.qanim (no cook). The download (144 MB) is the only slow part of a first start without the zip.
- **What it makes**: 14 takes -> 409 clips (94 756 frames, 17.5 MB compressed), `lafan_aim_stand` (aiming1 s1 frames
  954 - 1008); the calibration found 98 - 99 % of the knees' and elbows' bend about one hinge axis. The motion database
  121 838 -> 151 059 frames, 471 -> 287 jumps. Cruise forward / sideways / backward 7.63 (the generated sprints, kept) /
  2.63 (was 1.91) / 3.07 (was 3.65: the reversed CMU runs are out) m/s.
- **Memory**: clips 20.0 -> 37.6 MB, database 17.7 -> 21.9 MB: +21.8 MB of RAM, once (the set is shared by every
  character). Cache file 58.8 MB on disk.
- **Cost per character** (`vibe_animbench <asset> 2`, one thread, all at full detail): 1 - 256 characters 168 - 188 us
  before, 169 - 192 after; the game's mix of levels (8 / 24 / 64 / rest): 128 characters 65 -> 71 us, 512 17.3 -> 18.0,
  1000 11.2 -> 10.7. Searches still skip whole blocks. Within the budget.
- **Foot slide** (`vibe_animbench slide`, the real controller): planted slide 0.00 m/s at the run (4.0 m/s) in all four
  directions before and after (feet are locked at every pace); at a stroll of the NPC engine (1.35 m/s, `SLIDE_NPC`)
  0.21 - 0.24 m/s forward / diagonal before (16 - 18 % of the speed: a generated clip played at 0.17 m/s) -> 0.00 after
  (LaFAN walks). Fastest joint at the run 14 - 18 -> 20 - 21 rad/s, at the sprint 31 - 33 -> 23 - 39 (the `[asset]`
  bound is 45).
- **Side by side** (`vibe_animbench assets/character/soldier.qanim video <lafan>.qanim <dir>`: one script of keys, stick
  figures, `build/trshot/lafan_side_by_side_sticks.mp4`): planted slide per part before -> after: aimed walk 0 -> 0,
  run 0 -> 0, diagonal 0 -> 0, sideways 0 -> 0, aimed sidestep 0.02 -> 0.30, back-pedal 0 -> 0.04, quarter turns
  0 / 1.85 -> 0 / 0.01, a run arc 0 -> 0, stop-go 0 -> 0.02 - 0.16, running jump 0 -> 0, standing jump 0 -> 0, sprint
  0 -> 0.41, stops after a jump / the sprint 0 / 0 -> 0.29 / 0. (180-degree flicks: 1.6 -> 2.3, the view turned in one
  frame - the measure counts the turn.) Fastest joint 12 - 33 -> 18 - 38 rad/s.
- **The aim** (`vibe_animbench <lafan>.qanim aimfit`, seen from outside, standing, aimed): with the captured aim
  (aim_data 1, aim_blade 0.3) against the built pose (0): right shoulder joint +9.8 cm up / 5.8 cm back of its rest
  (built: +7.7 / 0.4 back), left +4.7 cm higher than the built pose's (-4.7 against -8.0); right collarbone 31 degrees
  up (built 27), left -19 (built -28, rest -9: the built pose dropped the support side's collarbone 18 degrees under
  rest, the capture 10); chest bladed 9 degrees against the gun (built 0; the performer's whole 30 bent the wrists
  26 - 32 degrees on the grips, hence aim_blade 0.3); butt to the shoulder pocket 0.6 cm (built 0.7), to the shoulder
  joint 10.6 cm (10.5). Pictures: `build/trshot/lafan_aim_front_after.png`, `_side_after`, `_fp_after`,
  `lafan_aim_before_after.png`.
- **Tests with the LaFAN asset in place of soldier.qanim** (not what CI runs - CI has no LaFAN): 165 of 168 pass. Left:
  aimed wrists on two bodies (asha 26.6 - 26.9, trey 25.1 degrees against the bound 25), at the ready one body (mikel)
  2.3 - 2.6 cm palm off the grip and 15.3 - 17.3 degrees wrist (bounds 2 cm, 15), a look 40 degrees aside 9.6 degrees
  off (bound 8; the LaFAN idle's head) and the first-person forearm 32 degrees off the line of sight (bound 38). With
  the shipped asset every test passes.

## Posture (2026-12-12, agent "gait")

The owner, playing 2c93d7a7: "the animations of our player are drunk ... our pose is too crumbled". Measured without the game
(`vibe_animgait`, tools/anim/gait_main.cpp; trunk = hips -> neck forward of vertical, knee = the carrying knee's bend,
hips = their height over the lower ankle in legs; the controller held 6 s on one input, third person, rifle at the ready):

| case | shipped clips (no LaFAN) | LaFAN cook v1 | LaFAN cook v2 |
|---|---|---|---|
| standing | Neutral_ID: trunk 1.5, knee 7.2, hips 1.008 | **sprint1_s2_id48 81 % + walk4_s1_id00**: trunk 22.5, chest 33.6, knee 32.4, hips 0.944 | sprint1_s4_id15: trunk 2.2, knee 10.1, hips 1.002 |
| walk 1.6 m/s | trunk 4.2, knee 13.8, head 41, hips 0.970 | **walk3_s4_p09 100 %**: trunk 4.6 (the lean of the pace puts the line right), head 51, knee 19.7, hips 0.932 | walk1_s5_p02: trunk 4.2, head 17, knee 16.1, hips 0.941 |
| run 4 m/s | knee 33.8, hips 0.889 | knee 35.8, hips 0.868 | knee 32.8, hips 0.851 |

Three causes, all in the data, none in the retarget's rotations (capture against retarget per take: trunk within 0.5 -
2 degrees, chest within 0.5, the knee's bend identical; the head line 8 - 9 degrees further forward on our joints, the
same in every take - joint placement, not a hunch):

1. **Bent-over pieces in the database.** The takes are four minutes of a script: between the runs the performer bends
   over with his hands on his knees, looks at the floor, picks things up. The cook cut out only frames with the hips
   low; bending at the waist keeps them high, so these pieces went in as idles and walks: 64 clips with a trunk p95 over
   50 degrees (walk2_s3_p27 101, sprint1_s4_id57 64 ...). Standing still the matcher played sprint1_s2_id48 (trunk 45
   mean) - the crumpled pose. Now `lafan_upright` drops a frame whose trunk leans more than `lafan_max_trunk_lean` (14
   degrees standing + 4 a m/s, 34 at most; 12 back) or that stands on a knee bent over 28 degrees.
2. **Stylised walk takes.** walk3 and walk4 are each performer's own style: walk4 s1 walks with the trunk 52 degrees
   forward, walk3 s5 51, walk3 s2 / s4 with the head bowed 36 - 39 (walk1: 21 - 27), walk2 s4 trunk 17 / head 49. The
   plain walk was 100 % walk3_s4_p09 - rounded back, head down, feet crossing in line. Out of `lafan_takes`; walk2 s1
   (clean: trunk 9, head 21) in.
3. **The capture's knees never straighten.** Over four minutes of walk1 the carrying knee's straightest 1 % of frames
   is still 9.6 - 10.2 degrees (run1 13.6, aiming1 6.6), standing 13 - 21 on average; a knee reaches 0 - 5 at each step.
   The soldier stood and walked on bent knees, the hips 3 - 4 % of the leg low. `RetargetParams::knee_unbend` (8 for
   LaFAN): each frame's bend b -> b - 8 (b / 2 under 16), the shin turned about the knee's own hinge, the foot's turn
   in the world kept.

Cook v2: 12 takes -> 371 clips, 60 455 frames (v1 409 / 94 756), database 116 758 frames (v1 151 059). Also: MotionBricks'
stairs probe (mbricks_policy.h `kStairsRise`) 0.12 -> 0.25 m in 0.6 m - 0.12 is an 11-degree slope, so on any hillside the
model walked (its trunk sways 1.5 - 3x the matcher's, the earlier "drunk"); 0.25 still takes a flight of stairs.

Pictures (`vibe_animgait player <asset> <zip> <prefix>`): build/trshot/gait_before_<case>.png and gait_after_<case>.png -
per case three moments, side and front, the capture's frame of the clip playing in grey (scaled to our legs) behind ours.

Open: on a straight walk or run the matcher jumps every step to the mirrored copy of the same step (1.8 - 2.8 switches a
second, each a mirror flip; the shipped set 1.2 at a walk, no flips) - LaFAN's walks curve, few straight strides match a
long straight path. Each switch is inertialised; not changed here.

## For the other animation work

- **MotionBricks targets** (`mbricks_planner.cpp`, its prefix list `Neutral_ / Crouched_ / cmu_ / hy_`): with LaFAN on, the
  database's standing locomotion is `lafan_*` (and `hy_sprint*`), so that list finds only crouched and sprint windows - it
  needs `lafan_` added (and `kTagArmed` ranges skipped or used as aimed targets). Not changed here (another agent's file).
- **NPC motion-matching queries**: the feature schema, the weights and the tags are unchanged; one new tag, `kTagArmed`
  (excluded unless `in.aiming && in.held == HeldItem::Rifle`). A trajectory fed into the query works the same on both sets.
- Clip indices of the shipped asset are unchanged in the LaFAN set (LaFAN's are appended); code that plays clips by name
  or index is unaffected. A test that loads `soldier.qanim` tests the shipped set, never LaFAN.

## Open

- Transitions slide a little more than with the shipped set in the side-by-side script (aimed sidestep 0.30, a stop after
  a jump 0.29, the sprint's start 0.41 m/s): LaFAN's contacts through the strict rule leave fewer frames locked. Not dug into.
- Starts, stops and turns are not tagged `kTagTransition` (the takes are cut only into standing / moving pieces).
- The cook is not cancelled by closing the game in the middle of a background download beyond the next chunk (a cook in
  progress finishes its takes first, about a second).
- The tests' hold bounds are met by the shipped set; with LaFAN a few bodies are 1 - 4 degrees over (see Measured).
- Watched in the game once (one recording, `build/trshot/lafan_game_after.mp4`); the "before" recording ran into a fence
  and shows little (`lafan_game_before.mp4`) - the side-by-side comparison is the stick-figure one.
