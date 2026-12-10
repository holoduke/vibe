# Action clips: motions made from text, played by name

Things a character does once - sits down, gets up, gets into a car - are **action clips**: clips
tagged `kTagAction`, never found by the locomotion search, played by name. As of 2026-11-25 they
are made with Tencent HY-Motion 1.0 (text to motion) on this PC.

## 1. Making a motion (outside the repo: `C:\Users\gillis\dev\hy-motion`)

- The model: a clone of github.com/Tencent-Hunyuan/HY-Motion-1.0 with a Python 3.10 environment
  made by `uv` (`C:\Users\gillis\dev\tools\uv\uv.exe`), weights in `ckpts/` (HY-Motion-1.0 3.9 GB,
  CLIP-L 1.6 GB, Qwen3-8B 16 GB).
- **16 GB of video memory is enough** with one local change: `HY_QWEN_BITS=4` loads the text
  encoder in 4 bits (`hymotion/network/text_encoders/text_encoder.py`, marked LOCAL CHANGE).
  Peak 11 - 12.5 GB a motion, a few seconds each, with the game running beside it.
- `vibe_generate.py <prompt file> --out <dir> [--seeds 11,23] [--only name,name]` - one line a
  motion, `text#frames#name` (30 frames a second). Writes `<name>_s<seed>.bvh`: the SMPL-H body
  (22 joints, root `Hips`), metres, +Y up, +Z forward, +X the body's left, 30 Hz.
  Prompt files: `vibe_prompts/npc.txt`, `vibe_prompts/car.txt`.
- **Check the checkpoint loaded.** The runtime takes the checkpoint's full path; given a bare
  file name it warns "Checkpoint ... not found, skipping model loading" and runs with random
  weights - motions that depend only on the seed and the length. (The first batch was that.)
- Judge a motion by its numbers before looking: hips height at start / lowest / end, travel,
  turn (an `awk` over the BVH's root channels does it). "Gets into a car" as first worded walked
  forward and never sat; "steps sideways and sits down onto a low seat" sits.
- Licence: Tencent HY-Motion 1.0 Community License - it does not apply in the EU, the UK and
  South Korea, and that covers the outputs. The user was told and chose to go on (2026-11-25).

## 2. Into the game

- Copy the chosen take to `C:\Users\gillis\dev\mocap\hy_actions\<clip name>.bvh` (the file's
  name is the clip's).
- Cook:
  `build/vibe_animcook.exe C:/Users/gillis/dev/mocap/100style/100STYLE assets/character/soldier_fp.qchar assets/character/soldier.qanim --cmu C:/Users/gillis/dev/mocap/cmu/bvh --actions C:/Users/gillis/dev/mocap/hy_actions`
  (`--actions`: every `.bvh` there, retargeted with `smplh_params()` in `anim/offline/retarget.cpp`.)
- Clips now: `sit_down`, `stand_up`, `sit_idle`, `car_enter`, `car_exit`, `stand_idle`, `stroll`,
  `fuel`, `till`, `walk_stop`; since 2026-11-25 also `bar_sit`, `bar_talk`, `table_eat`, `table_talk`,
  `cashier`, `cashier_take`, `look_crossed`, `look_hips`, `look_phone`, `look_far`, `walk_brisk`,
  `walk_tired`, `walk_pockets`, `walk_phone`, `drive` (unused). Prompt files `vibe_prompts/life.txt`, `walks.txt`.
  Loops: `action_in_place` (a walk played while the caller moves the body) and `action_warp_full`
  (hips on the seat for the whole loop).

## Death (2026-11-25): shot people react, then fall

- Takes: `vibe_prompts/shot.txt` (8 prompts x seeds 11, 23, 37). Every take stands still for one or two seconds before it reacts, so the chosen ones are CUT with `vibe_trim.sh <in> <out> <first> <last>` (in the hy-motion folder) to begin at the reaction. Chosen by the numbers of the hips (height at start / lowest, when they pass 85 % and 70 % of the start, travel):

  | clip | take | frames kept | the physics takes over at |
  |---|---|---|---|
  | `shot_front` | s37 | 6 - 80 | 1.63 s |
  | `shot_gut` | s11 | 43 - 100 | 1.07 s |
  | `shot_back` | s11 | 43 - 90 | 0.73 s |
  | `shot_head` | s11 | 28 - 70 | 0.63 s |
  | `shot_leg` | s11 | 7 - 55 | 0.77 s |
  | `shot_spin` | s11 | 33 - 90 | 1.00 s |
  | `shot_run` | s23 | 12 - 50 | 0.43 s |
  | `shot_walk` | s11 | 30 - 95 | 1.30 s |
  | `shot_knees` | s37 (`shot2.txt`) | 28 - 96 | 1.80 s |
  | `shot_side` | s11 (`shot2.txt`) | 36 - 88 | 1.07 s |

- (2026-11-27) The choice also looks at the side the bolt struck (a shoulder, the side of the chest, which leg) and every clip may be played left for right and turned up to 35 degrees so the body goes down the way the shot pushed: docs/ARCHITECTURE.md "Falling the way the shot drove".
- Played by `npc_world.cpp` (`pick_shot_clip`, `npc_dying_pose`): which clip follows from where the bolt struck (above 1.5 m the head, under 0.75 m a leg), from which side, and how fast the person moved. At the hand-over time (the hips have begun to drop) the pose becomes a ragdoll whose parts go on at the speed the clip moved them (`corpse_spawn(..., part_velocity)`); the fall and the landing are the physics'. On a seat, or in the middle of an act that warps the hips: the ragdoll at once.
- Not yet: players killed in multiplayer still buckle for 0.38 s and fall (multiplayer.cpp); seated people have no clip of their own.

## 3. Playing one (`CharacterAnimationInput`, `CharacterAnimator::action`)

- `action_clip` (from `find_clip`) and `action_time`: the caller owns the time. The clip's own
  travel from its first frame is kept.
- **Inertialisation**: into an action, between two, at a loop's wrap, into and out of the seat
  pose, and back to locomotion (`last_mode_`).
- **Motion warping**: `action_warp` + `action_hips` carry the hips over the clip to where this
  seat really is; `action_warp_from_start` for clips that begin there; `action_end_at_origin`
  takes the clip's travel out again so it ends where the model stands.
- **Feet**: a foot that stands (ankle under 24 cm) stays where the clip put it while the hips
  are warped - the leg is solved again (`fit_limb`).

## 4. Who uses it

The NPC engine (`src/npc`): `Act` (SitDown, StandUp, CarEnter, CarExit) with fixed times
(`kActTime`), in the `View` with its clock and the seat aimed at; 27 bytes an agent on the wire.
`vk_engine/npc_world.cpp` maps act -> clip, scales the clip to the act's time and gives the
warp target (a chair's seat, or the car seat from `npc_car_seat`). People at a till or a pump
loop `till` / `fuel`.

Hooks: `VIBE_NPC_ACT=<clip>` (everybody who stands plays it), `VIBE_NPC_WARM=<s>` with
`VIBE_LOG_NPC=1` (logs the moments acts begin, with the place - to stand there for a capture).

## Not done

- Walking still comes from the soldier's motion-matched set (raised upright); `stroll` is cooked
  but not used - it is not a cycle, and looping it needs a matched loop point.
- Looked at in sequences of captures: sitting down on a bench, getting into and out of a car.
  Getting up from a chair and the till / fuel loops play, but were not judged by eye.
- The right-hand passenger uses the same car clips as the driver (not mirrored).
- No hands on the door or the wheel during the car acts; no door moves.

## At the wheel (2026-11-25): the body is fitted to the car, not played from a clip

- The pose is made by rule (`CharacterAnimator::seated`), not from the `drive` clip (still unused): a clip's seat, wheel and pedals are never this car's.
- Each car's file (`assets/<car>/car.json`, `assets/jeep/jeep.json`) says where things are, measured from its model: `hip_driver` (the hip joint: the cushion's top + 10 cm, 13 - 17 cm in front of the backrest), `pedal_gas` (the middle of the accelerator's pad), `floor_y` (the footwell), `foot_rest` (x, z of the left heel), `seat_back_deg`. jeep.cpp `jeep_seat` / `jeep_seat_feet` hand them over as `CharacterAnimationInput::SeatExtras` (`take_seat`), for the player, other players and NPC drivers and passengers alike.
- The rule: the back against the backrest, unless the arms then do not reach the wheel with the elbows bent - then the trunk comes forward as far as it takes; the palms on the outside of the rim at a quarter to three, knuckles along it, fingers closed round it; the right heel on the floor behind the accelerator with the ball of the foot on its pad, the left foot on the floor beside the pedals; a leg too short for its pedal stops short of it with the knee bent (the sports car). The head turns a little with the wheel and is never quite still.
- Measured with scratch perl scripts over the `.mesh` text (cushion tops: jeep 0.63, pickup 0.78, saloon 0.38, sports car 0.30 m; pedals and floors likewise). A new car needs the same five entries, or it gets the old general pose.

## Round three (2026-11-25) - stopped before it was finished

- Made with HY-Motion (`vibe_prompts/life2.txt`, takes in `C:\Users\gillis\dev\hy-motion\vibe_out2`): `bar_idle`, `table_drink`, `table_idle` (two seeds each). NOT yet chosen, copied to `hy_actions` or cooked. Not made: `walk_relaxed`, `walk_swagger`, `look_watch`, `look_around`, `cashier_idle` (the run died when a game started beside it, with 13.2 GB peak; the second run was stopped).
- `npc_world.cpp` already names all eight: whoever stays takes turns (bar: `bar_sit` / `bar_talk` / `bar_idle`; eating: `table_eat` / `table_drink`; talking: `table_talk` / `table_idle` / `table_drink`; cashier: `cashier` / `cashier_take` / `cashier_idle`; standing: `look_around`, `look_watch` beside the four there were; walking: `look % 8` 5 `walk_relaxed`, 6 `walk_swagger`). A name the cooked set does not have falls back to the clip used before, so nothing breaks until they are cooked. When the two walks are cooked, set their paces in `npc::kPace[5]`, `[6]`.
- The soldiers' run is still the motion-matched run (real capture, rifle in the hands); no clip was made for it.
- **Finished later that day.** The five that were missing were made (`C:\Users\gillis\dev\hy-motion\vibe_out3`, one run, 13.2 GB peak with no game beside it) and all eight chosen by their numbers (scratch `takes.pl`: hips height, travel, turn, how far the last frame is from the first, how much moves) and cooked - 41 action clips in the set:

  | clip | take | why |
  |---|---|---|
  | `bar_idle` | s11 | the last frame nearer the first (1.8 against 4.2 degrees a channel), more movement |
  | `table_drink` | s23 | nearer a loop (1.8 against 3.9) |
  | `table_idle` | s11 | nearest a loop of all (0.9), moves more |
  | `cashier_idle` | s23 | the hips turn 16 degrees, not 31 |
  | `look_around` | s23 | wanders 0.28 m, not 0.65 |
  | `look_watch` | s23 | 9.6 against 16.3 at the wrap |
  | `walk_relaxed` | s23 | straighter (turns 11 degrees over 10 s); 0.88 m/s cooked - `npc::kPace[5]` = 0.82 |
  | `walk_swagger` | s11 | ends straighter; 1.25 m/s cooked - `npc::kPace[6]` stays 1.0 |

  None of the eight was looked at one by one in the game.

## Life layers (2026-11-25): nobody is the same picture as the next

Two people who play the same clip were the same picture a few frames apart. Now everybody is
somebody, and whatever plays - locomotion, an action clip, the seat pose - has layers on top.
`src/anim/life_layers.cpp`, `src/anim/person_style.h`; the order is fixed:

| | layer | kind | what |
|---|---|---|---|
| - | base | | motion matching, an action clip (inertialised), or the seat pose |
| a | posture | additive, constant | `PersonStyle`: slouch, a lean, shoulders up / dropped / one higher, head tilt / turn / nod, arms held out, on a seat the feet out or tucked, wider or closer |
| b | clip layer | override, masked | `layer_clip` over `LayerMask` (UpperBody, Head, ArmLeft, ArmRight, Arms; a weight a joint, feathered down the spine). The animator owns its clock and its weight (`AnimTuning::layer_halflife`); it lets go for a moment where the clip wraps |
| c | breathing, weight | additive, own clocks | chest and shoulders at the person's own rate; the weight to one leg (standing: the hips move, the feet are solved back) or one side of the seat |
| d | gesture | override, one arm | `Gesture`: ScratchHead, RubNeck, CheckWrist, Shift, Wave. The arm is solved from rest to a place on the body and blended in and out. A fidget is one the animator starts by itself (`fidgets`, `fidget_arms` = the hands that are free); any can be asked for (`gesture` + `gesture_seq`) |
| e | look | additive, limited | head, neck, chest and eyes to `look_at` some of the time (`look_weight`: 1 now and then, 2.5 mostly, 4+ fixed; a new `look_id` catches the eye soon), else a side, a sweep, nowhere. Measured from the head the layers below made and limited from the chest (`look_yaw_max` 60 degrees, `look_pitch_up` / `_down`), so a clip that turns the head is not turned twice |
| - | fitting | | feet (locks, or the action's standing feet), the seat's hips, hands on a weapon or a wheel |

- **Who somebody is**: `person_style(id)` - everything from one number, so the same on every machine and every time that person is shown. Besides the posture it gives the caller `phase` (where in a loop this person starts), `rate` (playback 0.93 - 1.07) and `mirror` (`action_mirror`: the clip left for right, its travel too). `individuality` 0 (the players' soldiers) = nobody in particular: no offsets, the old behaviour.
- **Opting in**: locomotion always had the look, the breath and the weight shift; an action clip or the seat pose gets them with `life_on_clip` (somebody who stays - not sitting down, not dying). A driver at a wheel keeps the pose he had.
- **Every weight is eased** (the clip layer by a spring, a gesture at 4 a second at most, the look by its own spring, clamped to its limits), so something that ends early - shot in the middle of a wave - lets go without a jump.
- **What the station's people get** (`npc_world.cpp` "WHAT IT PLAYS", "COMBINED", "THE LIFE LAYERS"): their own phase, pace and - except the cashier, the pump and the till - side; a second clip part of the time (talking arms on `table_idle`, `bar_talk`'s head on `bar_idle` / `bar_sit`, `look_around`'s head on somebody who walks or stands, a phone or `sit_idle` upper body on a plain seat); fidgets with the hand that holds no fork or glass; and something to look at - the player within 3.5 - 4.5 m, a car that drives past (those outside, and whoever eats by the window), whoever is talked to (the next stool, across the table, the customer at the counter), the plate or the glass, the player out to 9 m. The more curious half of those on foot wave once when the player comes within 6 m in front of them.
- Hooks: `VIBE_NPC_NO_LIFE=1` (everybody as the bare clip, to compare), `VIBE_NPC_GESTURE=<1..5>` (everybody does that gesture every five seconds), and `VIBE_LOG_NPC` says per body the clip, "mirrored", the second clip, the gesture and where the head is.
- Tests (`tests/anim/test_animator.cpp`, tag `[life]`, the real asset): two ids on one clip at the same moment differ and one id twice does not; mirrored is the reflection; the look reaches a target at 40 degrees, stops at the limit for one at 95, ignores one behind, keeps the limit on a clip that turns the head itself; a wave goes up and comes back with the feet where the clip has them; an upper-body layer on the seat pose changes the hands and not the legs.
- Cost: not measured. Per body a handful of joint turns; one more clip sample while a clip layer is in; one two-bone solve while a gesture runs. Posture at every level of detail, the clip layer to level 2, the rest to level 1.
- Not done: no gesture uses both arms; a gesture's hand does not know the head's real size (the wrist is put 16 cm beside the head joint); the eyes need the face joints and level 0; players' soldiers get none of the posture (`individuality` 0); nothing of this crosses the network - each machine draws the same person's own style, but fidgets and glances run on each machine's own clock.

## Desk work, pointing, talking (2026-11-26): made by rule, not from clips

The pavilion's people needed five new motions: typing seated, reading seated, leaning back, pointing while standing, talking while standing. They are NOT text-to-motion clips. Two reasons: the generator needs 11 - 13 GB of video memory and the game was running beside it (8.8 of 16 GB in use; the last run with a game beside it died), and a desk clip's keyboard is never where this desk's is - the hands would have to be solved to the real keyboard anyway. So they are built on what was there:

- **At a desk** (`npc::View::style` 4 of a seat; `npc_world.cpp` "AT A DESK"): the animator's seat pose (`CharacterAnimator::seated`, the one the cars' passengers use) with the wrists given every frame - `seat_desk` (the hands lie flat, fingers forward), `seat_typing` (0 .. 1: each finger goes down and up at its own moment, in bursts with pauses), `seat_back` (how far the back leans). The keyboard's place comes with the seat (`View::aim`, from `assets/office/office.nav`); the mouse lies 30 cm to its left, the screen a hand behind it and 30 cm up. Four things in turn, 13 s or so each, each person at a moment of his own: **typing** (both wrists before the keys, wandering along them), **reading** (the left hand on the mouse, moving it now and then, the right at rest on the desk's edge, the back a little further back), **leaning back** (21 degrees, the forearms on the armrests, the head free to look about), **turned to the neighbour** (the head fixed on whoever sits at the next desk, the right hand talking). The wrists go from one place to the next eased over a fifth of a second; the fingers stop while a hand is on its way. The head is the look layer's: the screen most of the time, the player who comes close. `VIBE_NPC_DESK=<0..3>`: everybody does that one.
- **Lying** (2026-12-06; a `sunbed` or `towel` seat, `npc_world.cpp` "ON A SUNBED"): the seat pose tipped back, with `seat_feet` and `CharacterAnimationInput::seat_lie_l / seat_lie_r` - the share of its own length each leg is stretched to along the line from the hip to the heel's place (0.965 out, 0.88 a knee a little drawn up). A fixed heel distance bends every leg that is longer than it: knees in the air. Lying, the head rests back with the trunk (the seat pose otherwise keeps it level). The hips belong in the fold of the backrest - 0.09 m from the hinge - or the back hangs over it. Test `[lying]`.
- **Pointing** (`Gesture::Point`, `life_layers.cpp`; style 5 of somebody standing): the arm on the side the thing is goes out toward `gesture_at` (the colleague's screen, a screen of the mission wall), not quite straight, the first finger out and the others closed, stirs a little and comes back; every six seconds or so. The head looks where the arm points.
- **Talking** (`Gesture::Talk`; style 6, and at a desk turned to the neighbour): a forearm up in front of the body, the open hand going out and back and up and down on two slow beats. Each person at moments of his own, so in a group now one talks and now another; the head goes to whoever stands nearest.
- **Looking at something** (style 7: the rocket from the apron, the pad from the pavilion's glass, the hall from the mezzanine's rail): the head fixed on `View::aim` by the look layer, the trunk leaning back with a look that goes up.
- **Fingers on every action clip** (`CharacterAnimator::action`): the clips come from a body of 22 joints - no fingers - so every hand was the rest pose's, flat and spread. A hand that holds nothing now hangs with its fingers a little curled.
- Not done: no clip for getting on to a task chair (the same `sit_down` as for a bench, begun beside the chair: the body goes sideways through the armrest); the chairs do not turn or roll; nobody carries anything; the meeting table's people play the diner's `table_talk`. Seen in stills only - how the typing, the pointing and the talking MOVE has to be judged in play.

## Carrying things (2026-11-27): a hold layer, made by rule

People carry a box, a clipboard, a tablet, a coffee cup, a bag, a toolbox or a phone (npc.h `Item`;
docs/ARCHITECTURE.md "What people carry"). NOT text-to-motion clips: a test game was running when this
was made (the generator needs 11 - 13 GB of the 16), and a clip's cup or table is never where this
one's is - the hands have to be solved to the real thing anyway.
- `CharacterAnimationInput::hold_hands` / `hold_grip` / `hold_fingers` / `hold_palm` / `hold_curl`
  (model space): `anim/hold_layer.cpp`, the LAST layer - after locomotion, an action clip or the seat
  and after the life layers. Each holding arm is solved to its grip (two bones, the elbow out and
  down, the hand turned to the grip's fingers and palm, the fingers closed by `hold_curl`), eased in
  and out with `hold_halflife` (0.12 s). A hand not holding keeps what the layers below gave it.
- What the hand does with it is moved by the caller (`npc_world.cpp` "WHAT THEY CARRY", `carry::carried`):
  a sip from the cup every 9 - 15 s (2.6 s, to the mouth and tilted), the board / tablet / phone up
  to be read part of the time with the head on it (a glance while walking), the box in both hands in
  front of the belly, the bag and the toolbox at the side on a straight arm.
- Setting down and taking up (acts `PutDown` 1.7 s, `PickUp` 1.6 s at `View::aim`): the hands to the
  place by half the act (the item is there from then on / until then), the body bent down to a low
  place through `crouch`, the head on the place. No clip plays meanwhile (the motion-matched stand).
- Not checked in motion; nothing of it measured. `VIBE_NPC_NO_CARRY=1`: nobody carries anything.

## Getting in and out of a car, the player (2026-11-27)
The player's own sequence (docs/ARCHITECTURE.md "Getting in and out of a car") plays `car_enter` / `car_exit` warped to the real seat (mirrored for the right door) between procedural parts: the walk (motion matching), the hands on the handle, the door's pull, the roof edge or the grab handle (the hold layer), the shut and the slide in the seat pose. No new clips were generated: with the owner's game running 10.9 of the 16 GB of video memory were in use, the generator needs 11 - 13. Clips that would make it better, when the generator can run: `car_open_door` (a hand pulls a door open while stepping back), `car_enter_low` (drops into a low seat), `car_enter_high` (steps up, a hand above), `car_lean_out` (a passenger leaning out of a window with a rifle).

## Everyday things from real capture (2026-11-29): 69 CMU takes as action clips

- `vibe_animcook ... --cmu-actions C:/Users/gillis/dev/mocap/cmu_actions`: every `.bvh` there is an action clip of its file name, retargeted with `cmu_params()` (as the CMU runs). The full cook line is now
  `build/vibe_animcook.exe C:/Users/gillis/dev/mocap/100style/100STYLE assets/character/soldier_fp.qchar assets/character/soldier.qanim --cmu C:/Users/gillis/dev/mocap/cmu/bvh --actions C:/Users/gillis/dev/mocap/hy_actions --cmu-actions C:/Users/gillis/dev/mocap/cmu_actions` (211 clips, 38 MB).
  **Since 2026-12-01 add `--loco C:/Users/gillis/dev/mocap/hy_loco`** (229 clips, 39 MB): 18 text-to-motion
  takes cooked as LOCOMOTION (`hy_sprint_*`, `hy_sprint_start_*`, `hy_sprint_stop_*`, `hy_run_start_*`,
  `hy_run_stop_*`, `hy_run_pivot_*`, `hy_run_turn_left/right_*`), found by the motion-matching search like
  the capture. Prompts `C:/Users/gillis/dev/hy-motion/vibe_prompts/loco.txt` (three seeds each, out to
  `vibe_out_loco`), chosen by their root speed per half second (scratch `bvhroot.pl`: the sprints run at
  6.4 - 7.5 m/s, the stops come down to 0.2 - 0.4, the starts reach 6 - 7.6). Discarded: `run` (a 2.2 m/s
  jog - the CMU runs are better), `walk`, `walk_start`, `walk_stop2` (barely moved). Their feet slide in
  stance, so the cook pins each stance's foot and re-solves the leg (`clean_foot_skate`, raw_clip.h);
  every clip's contacts are then recomputed by the strict rule (`relabel_contacts_strict`) -
  docs/ARCHITECTURE.md "Foot contacts and foot skate, in the cook".
  (2026-12-02, round 3) More loco prompts tried, none cooked in: `loco2.txt` (`side_*`, `run_counter`),
  `loco3.txt` (`sidewalk_*` 1.2 - 1.4 m/s, `jog_counter` ~2 m/s), `loco4.txt` (`sidefast_*`, `sidehurry_*`),
  `loco5.txt` (`sidebrisk_*`, seeds 11 / 23 / 37 / 51 / 67), outputs `vibe_out_loco2..5`. The sidesteps
  either come out at 1.2 - 1.4 m/s (good feet, but they move the strafe flip onto a sprint start) or faster with
  flight phases / a gallop; why each was dropped: docs/ARCHITECTURE.md, posture entry, "ROUND 3".
  (2026-12-03, round 4) `C:/Users/gillis/dev/mocap/hy_loco/stretch.txt` + `stretch/`: four `sidewalk_*` takes
  (from `vibe_out_loco3`) cooked with their steps 1.24 - 1.42 times as long (`stretch_stride`, raw_clip.h) as
  `hy_sidewalk_*_x<scale>` - the aimed sidestep at 1.68 m/s. The cook line is unchanged.
- Which take is which clip: `C:/Users/gillis/dev/mocap/cmu_actions_src/list.txt` (name, CMU subject_trial; fetched from raw.githubusercontent.com/una-dinosauria/cmu-mocap/master/data/NNN/NN_MM.bvh). The database's own index of 18 subjects, parsed: `C:/Users/gillis/dev/mocap/cmu_idx/all.tsv`.
- `st_*` standing (drinking, a phone, laughing, waving, shrugging, stretching, waiting, hand signals, a camera, headphones, a jacket ...), `wk_*` work (washing a window, sweeping, mopping, digging, raking, a heavy box, planting, hanging a picture ...), `ex_*` exercise.
- Played by `npc_world.cpp` "MORE TO DO": somebody who stands does one of a list for their dress every other 13 s (only takes that stay in place and last 4 s or more). The `wk_*` with a tool in the hands, the `ex_*` and the long takes are cooked but nobody plays them yet - they need places (somebody sweeping the hangar, soldiers at exercise on the apron).
- Not made: `C:/Users/gillis/dev/hy-motion/vibe_prompts/lively.txt` (60 text-to-motion prompts, the seated `si_*` among them) - the generator found the video card in use by a running game and never produced a take. `npc_world.cpp` already names some of them; a name the set lacks is skipped.
- A cap for every head (`people_cap_<n>.qchar`, make_people.py `make_cap`): one cap fitted to the soldier's skull was worn by all eight faces and the larger heads came through it. `VIBE_PEOPLE_GEAR=<0|1|2>`: everybody wears nothing / the helmet / a cap.
- (later that day) **Physical training**: spots of kind `drill` (make_airfield.py `nav()`: six in two ranks and one who leads, on the lawn west of the operations building), role `Drill` in `npc.cpp` (one soldier a spot, `View::style` 8); `npc_world.cpp` plays `ex_warmup` / `ex_jacks` / `ex_stretch` / `ex_lift` / `st_flex`, the whole squad the same one, changing every 40 s. **Technicians at a thing** (`Pose::Work`, style 0) take turns over `till`, `wk_plant` (on a knee), `wk_hang_picture` (reaching up), `wk_slice`, `wk_mix`, `wk_pickup`, `wk_chalkboard`, `wk_paint`. **Room lights**: one for the shader every 9 m along a room (the long rooms' ends were dark by day).

## Dancing and groups at the bar (2026-12-07)

The owner: "make at least 20 animations for dancing" and "in the bar also let people or groups stand together and
have some kind of interaction". The beach bar's evening (docs/ARCHITECTURE.md "The bar's evening") had a dance made
by rule (`beachparty::dance_pose`); its dancers and the bar's standing groups now play clips.

**Made**: HY-Motion, `C:\Users\gillis\dev\hy-motion\vibe_prompts\dance.txt` (28 dances + 9 for the groups, 10 s / 8 s,
seeds 11, 23, 37 -> `vibe_out_dance`, 111 takes). `vibe_generate.py --free-text` (a LOCAL change): every prompt's text is
encoded first and the 4-bit text model freed - 7.9 GB peak instead of 14, so it runs beside a test game (the plain
run stalled for 13 minutes a take with another agent's game on the card); takes already written are skipped.

**Cooked** (`vibe_animcook ... --dance C:/Users/gillis/dev/mocap/hy_dance --loops C:/Users/gillis/dev/mocap/hy_loops`,
after every other set so the old clips keep their places; the rest of the cook line as above - the asset without
the two new switches is byte for byte the one before). `anim/offline/beat_loop.h make_loop`:
- the loop: the stretch of the take (after its first 0.8 s) of 1.6 .. 6.5 s that comes back to itself best (pose,
  velocities, root drift and turn), longer preferred a little; the seam left is spread over the loop, so the last
  frame IS the first;
- the beat: how many beats that loop holds (2 / 4 / 8 / 16: the count whose tempo is 70 .. 150 and at whose beat the
  hips' bob and the limbs' speed repeat best); resampled so a beat is 0.5 s of clip (120 a minute); turned round so
  frame 0 is where the hips are lowest on a beat; facing forward (the loop's mean), root from the origin;
- the floor: the lower foot's 5th-percentile ankle at its rest height, stances pinned, legs solved (`clean_foot_skate`).
- `--loops`: the same without the beat (3 .. 7 s at the take's own pace) - the talkers.
- The cook prints per clip: tempo, beats, where in the take, the seam before it was closed, the hips' bob on the
  beat, the trunk's lean, how far it wanders, the floor shift, the stances pinned, the slide left.
  `VIBE_COOK_LEAN=1`: every action clip's mean trunk lean (the "hunched" check).
- **Chosen** by those numbers (scratch `dance_score.pl`: seam, wander, slide, lean, floor) and by contact sheets
  (`vibe_animbench <asset> sheet <clip> <out.png> [frames] [seconds]`: stick figures, front and side). Which take is
  which clip: `hy_dance/list.txt`, `hy_loops/list.txt`.

| clip | level | made at (bpm) | beats | seam cm | slide cm/s | lean deg |
|---|---|---:|---:|---:|---:|---:|
| `dance_body_roll` | calm | 107.5 | 4 | 6.4 | 0.2 | -0.1 |
| `dance_head_nod` | calm | 98.6 | 4 | 6.5 | 0.3 | 7.1 |
| `dance_hip_sway` | calm | 70.6 | 2 | 10.2 | 0.2 | 7.8 |
| `dance_salsa` | calm | 73.5 | 2 | 19.1 | 1.9 | 2.7 |
| `dance_slow_sway` | calm | 79.1 | 4 | 7.5 | 0.7 | 5.2 |
| `dance_step_touch` | calm | 70.6 | 2 | 12.1 | 1.5 | 9.3 |
| `dance_two_step` | calm | 73.5 | 2 | 5.7 | 1.9 | 6.2 |
| `dance_wave_sway` | calm | 75.0 | 2 | 6.4 | 0.4 | -4.5 |
| `dance_arm_roll` | groove | 130.9 | 4 | 4.4 | 0.4 | 0.7 |
| `dance_disco_point` | groove | 81.4 | 8 | 16.4 | 2.5 | 0.4 |
| `dance_drink_bounce` | groove | 97.3 | 4 | 11.9 | 2.2 | 5.9 |
| `dance_shimmy` | groove | 70.6 | 2 | 16.5 | 0.5 | 5.6 |
| `dance_side_clap` | groove | 90.6 | 8 | 11.5 | 3.1 | 0.7 |
| `dance_spin` | groove | 122.0 | 4 | 13.6 | 0.4 | 9.2 |
| `dance_sprinkler` | groove | 72.0 | 2 | 8.8 | 0.2 | -3.7 |
| `dance_twist` | groove | 83.7 | 4 | 9.8 | 0.7 | 9.5 |
| `dance_arm_wave` | peak | 88.9 | 4 | 11.0 | 0.1 | -1.6 |
| `dance_clap_overhead` | peak | 87.8 | 4 | 5.2 | 1.0 | -7.2 |
| `dance_jump_hands` | peak | 135.8 | 4 | 8.6 | 5.5 | -3.1 |
| `dance_kick_step` | peak | 75.0 | 2 | 12.2 | 2.9 | 9.7 |
| `dance_shuffle` | peak | 88.9 | 4 | 18.3 | 3.3 | 4.6 |
| `grp_listen` / `grp_talk_a` / `grp_talk_b` / `grp_laugh` | the groups | - | 4.6 / 4.2 / 4.3 / 5.1 s | 1.1 / 7.6 / 4.0 / 12.1 | <= 0.5 | 2.0 / 7.0 / 2.9 / 2.8 |

  Dropped: `robot` (all three takes bow 20 - 26 degrees), `cheer` and `fist_pump` (seams 25 - 45 cm, feet slide
  8 - 23 cm/s), `running_man` (leans 30 - 40), `lean_back`, `swing` (slide 15 - 48 cm/s); `toast`, `listen_sip`,
  `handshake`, `hug`, `stand_upright` were made but are not cooked (the glass and the hands are placed by rule, below).

**Played** (`engine/bar_crowd.h`, tests `[barcrowd]`; `npc_world.cpp` "THE BAR'S CROWD"): see docs/ARCHITECTURE.md
"Fourth pass (2026-12-07)". Clip time = the track's beats x 0.5 x (1, 1/2 or 2: whichever is nearest the clip's own
pace; never more than 1.41 x off it), so a step lands on the track's beat at any tempo.

**The hunched backs at the bar**: measured (mean trunk lean, hips -> neck, `VIBE_COOK_LEAN`): the stool clips
`bar_talk` 30, `bar_idle` 22, `bar_sit` 15 degrees; the standing talkers' old clips `st_laugh_b` 17, `st_laugh_c` 16;
the new standing ones 2 - 7. So the bar's STANDING groups are upright now; the people on the STOOLS still play the
old seated clips and still lean - not changed here.

Not done: no clip was judged moving in the game (stills, contact sheets and numbers only); the generated dances repeat
only weakly beat by beat, so how well a move "sits" on the beat is the cook's guess (the loop and its length are exact,
the accent within it is where the hips are lowest); a hug and a handshake are the hold layer's hands on a standing
clip, not a two-person capture - the bodies do not touch exactly.

## Comparing generators (2026-12-07): a second text-to-motion model on our body

A side-by-side test of the generator we use against a second one, on the same ten NPC prompts, on our character in the game. Nothing of it is in the game's clip set; the clips and models stay outside the repo.
- **The second model** (outside the repo): `C:\Users\gillis\dev\kimodo` (code, uv venv, `vibe_cmp.py` = our prompt file -> takes with and without constraints), weights in `C:\Users\gillis\dev\kimodo_ckpt` (the motion model 1.1 GB; its 8B text encoder, 15 GB, runs on the CPU: `TEXT_ENCODER_DEVICE=cpu`, about 1.2 GB of video memory, 2.5 - 3 s a clip). It writes the SOMA body (77 joints).
- **Into the cook**: `perl tools/anim/soma_to_smplh.pl <in.bvh> <out.bvh>` turns a SOMA motion into the 22-joint SMPL-H BVH the `--actions` path reads (world rotations carried over; checked: the converted joints land within 3 mm of the original). Cooked into a SEPARATE set (`--actions` on a copy of `hy_actions` plus `bake_hy_*`, `bake_kim_*`, `bake_kpp_*`, written outside `assets/`) and loaded with `VIBE_ANIM_ASSET=<path.qanim>`.
- **Pictures**: `bash tools/anim/strips.sh <shot> <turn deg> <clip,clip,...> BUILD=<you> VIBE_ANIM_ASSET=...` - the body in front of the camera shows each clip as cooked (sampled straight: no blending, no feet fitted, no life layers) at six moments, one picture each (`VIBE_BODY_CLIP`, `_POSES`, `_HOLD`, `_FROM` in player_body.cpp, with `VIBE_SHOT_SEQ`); it stands on the ground where it is, not at the camera's feet.
- **Numbers**: `perl tools/anim/motion_metrics.pl [--flat=<m>] <bvh ...>` on the 22-joint BVH: foot slide while planted, sinking below the level the cook puts on the ground, joints past a human range (knee sideways / over-straight, elbow out of its plane, wrist, head), shake of the upper body. `--flat` is the model's toe-below-ankle on a flat foot (HY-Motion 0.036, the SOMA body 0.048).
- Results, pictures and the ranking: the report of 2026-12-07 (pictures `build/trshot/motion_cmp_*.png`, not kept in the repo).

## The bar clips (2026-12-07): made with the second model, with constraints

The owner: the people at the bar look "sometimes very unnatural". The stool clips (`bar_sit`, `bar_talk`, `bar_idle`) were
text-to-motion takes on a chair-height seat (hips 0.50 m over the ankles: in the game the legs hung down past the stool to
the floor, the hips slid off its front) and `bar_talk` sat hunched over the counter (30 degrees); the beach bar's
bartender (`npc_world.cpp` stand style 12: `wk_mix`, `wk_slice`, `till` by turns) played two capture takes of mime
(`wk_mix` began in a T-pose, the legs wide). Now all five are takes of the second model of "Comparing generators" above, made
against the game's real bar:
- **The bar, measured** (`tools/beach/make_beach.py stool()` / `bar()`, the station's by the same rule): the stool's seat
  0.78 m up, the counter's top 1.08 m, its near edge 0.47 m in front of the stool's middle, the foot rail 0.18 m up 0.53 m
  in front; the game plays a stool clip with the hips 0.10 m over the seat and 8 cm toward the counter (`npc_world.cpp`
  "AT THE BAR"), and the rest layer puts a hand near the counter on it 6 - 16 cm past the edge. The bartender stands 0.34 m
  behind the inner edge of the top (0.50 m from its board).
- **Made by** `C:\Users\gillis\dev\kimodo\vibe_bar.py --out <dir> --seeds 11,23,37,51,67` (outside the repo; its clip
  table holds the texts and the constraints), joint positions every 5 frames in the generator's frame (hips at x = z = 0,
  facing +z, floor at 0):
  - every stool clip: the hips (0, 0.88, 0), the ankles over the rail (+-0.12, 0.28, 0.36); the trunk straight at a lean
    (chest, neck and both shoulders where the model's own upright trunk has them, turned forward: `bar_idle` 15 degrees,
    `bar_sit` 10, `bar_talk` 8 every 10 frames); `bar_idle` both wrists on the top (+-0.13, 1.115, 0.50); `bar_sit` the left
    wrist there, the right on the top for frames 0 - 70 and 175 - 240 and at the mouth (-0.08, 1.37, 0.21) for 112 - 132
    (the drink); `bar_talk` the left wrist on the top, the right free (it gestures; the head and shoulders turn).
  - the bartender: the feet planted, the hips 0.98 m; `wk_mix` both wrists on the top (0.45 m out) at the start and end,
    shaking in front of the chest (1.33 / 1.43 m by turns every 8 frames) between, the right hand pouring at the top;
    `wk_slice` the left wrist holding the fruit on the board, the right going 1.13 / 1.20 m by turns (the knife). Trunk
    10 / 14 degrees every 10 frames.
  - the loop: a second pass with the whole body at the last two frames as the first pass had it at its first two;
    then `perl tools/anim/loop_close.pl` spreads what is left of the seam (2 - 10 cm) over the last 1.5 s - the last
    frame IS the first.
  Tried and dropped: the elbows on the counter as well (the model rounded the back over the counter again, 35 - 48
  degrees, and missed the elbows by 10 - 13 cm - with the edge 0.39 m ahead of the hips the forearms cannot lie on the top
  without leaning that far); the head held too (it fought nodding and turning: neck past range); text and hands alone
  (24 - 43 degrees - the model leans on a counter whatever the text says).
- **Chosen** (`kimodo_out/bar6`, numbers by `motion_metrics.pl`, which now also gives the trunk's lean, the hips' height
  and a loop's seam; stick-figure sheets `vibe_animbench <asset> sheet`): `bar_idle` seed 51, `bar_sit` 11, `bar_talk` 51,
  `wk_mix` 37 and `wk_slice` 37 with the model's foot clean-up. In `C:/Users/gillis/dev/mocap/hy_actions` under the
  clips' names (so no code change); `wk_mix` / `wk_slice` moved out of `cmu_actions`. The old files:
  `C:/Users/gillis/dev/mocap/hy_actions_old/` (README there says how to undo).

| clip | lean deg (world / cook) | hips over ankles m | seam cm | joints past range % | upper-body shake mm |
|---|---|---|---|---|---|
| `bar_idle` old -> new | 7 / 22.4 -> 17 / 20.6 | 0.50 -> 0.58 | 3.0 -> 0 | 100 (knee) -> 0 | 0.22 -> 1.49 |
| `bar_sit` | 4 / 15.1 -> 12 / 14.7 | 0.52 -> 0.60 | 5.8 -> 0 | 100 (knee) -> 0 | 0.40 -> 1.15 |
| `bar_talk` | 29 / 30.1 -> 11 / 12.5 | 0.51 -> 0.58 | 7.2 -> 0 | 100 (elbow) -> 0 | 0.74 -> 0.89 |
| `wk_mix` | - / 6.0 -> 5 / 6.8 | standing | (T-pose frame) -> 0 | - -> 0 | - -> 1.35 |
| `wk_slice` | - / 4.0 -> 11 / 14.0 | standing | - -> 0 | - -> 0 | - -> 0.71 |

  (world: hips -> neck from upright; cook: `VIBE_COOK_LEAN`, forward in the body's frame.) The old stool clips' small
  world lean hid a rounded upper back; the new ones lean a little more as a whole and keep the back straight.
- **Cooked** with the whole line (it gives the committed asset byte for byte with the old takes; 277 clips, the dances and
  the groups' loops among them):
  `build/vibe_animcook.exe C:/Users/gillis/dev/mocap/100style/100STYLE assets/character/soldier_fp.qchar assets/character/soldier.qanim --cmu C:/Users/gillis/dev/mocap/cmu/bvh --actions C:/Users/gillis/dev/mocap/hy_actions --cmu-actions C:/Users/gillis/dev/mocap/cmu_actions --loco C:/Users/gillis/dev/mocap/hy_loco --dance C:/Users/gillis/dev/mocap/hy_dance --loops C:/Users/gillis/dev/mocap/hy_loops`
- **The bartender's gestures**: her life layer scratched her head / rubbed her neck over the shaker (`fidgets` 1.0 for
  everybody standing) - the forearm went through her head. `npc_world.cpp`: style 12 has no fidgets.
- Pictures: `build/trshot/barclips_before_*.png` / `barclips_after_*.png` (beach bar at 19.8 h, close / side / 3-4 / the
  bartender; the station's diner). Not done: the generated hands meet the top only within ~5 cm (the rest layer places
  them); a stool clip in the station's diner is the same clip (same geometry); the provenance string the cook writes for
  `--actions` still names the first generator.

## CMU clips: the collarbone by its turn (2026-12-07, agent "limbs")
`retarget.cpp cmu_params` maps CMU's LeftShoulder / RightShoulder by their turn from rest, no longer by the direction of the
bone to the arm: that bone starts at CMU's spine and points 13 - 34 degrees up, so every CMU clip (the standing people's
`st_*`, the workers' `wk_*`, `ex_*`, the CMU runs) had the shoulders shrugged 7 - 12 cm (docs/ARCHITECTURE.md "Shoulders, and
no limb inside a body"). Re-cooked with the full cook line above: only the CMU clips change (100STYLE and the SMPL-H takes come
out as before). Whoever cooks next with a new take gets it by itself - nothing to do.

## The clip audit (2026-12-08, agent "animpol"): every clip measured, the worst fixed where they come from

The owner: "continue working making the animations perfect" (poses "sometimes very unnatural"; "when people take a seat they
turn a full circle sometimes. same when they stand up"). Measured first, over every cooked clip and every build:

- **Arms through each other** (2026-12-08, stage 2b): the cook also takes crossed forearms out of each other in every action
  take (`separate_arms`, raw_clip.h: the front arm moved out; changed `look_crossed`, `shot_spin`, `st_cold`); recooked with the
  full line. docs/ARCHITECTURE.md "MetaHuman people, stage 2b".
- **Per body** (2026-12-08, MetaHuman stage 2): `vibe_animbench <asset> builds [out.md] [filter]` (`builds_fit`: with
  engine/build_fit.h) - every clip on every build's own body, the MetaHumans included: feet, seats, lying, contact wrists, limbs in
  the body and in what, flesh sizes; `twist` - how far the limbs roll against their parents (docs/ARCHITECTURE.md "MetaHuman people,
  stage 2").
- **The tool**: `vibe_animbench <asset> audit [out.md] [name filter]` (run from the repo root) - per clip: foot skate while a
  foot is planted (cm/s, mean and 95th percentile; planted = the ankle within 3 cm of that foot's own floor), feet under the
  floor / hovering, joints past a human range (knee / elbow bent the wrong way or sideways, wrist bend and twist, head against
  the chest, trunk twist / side bend / bow), pops (a joint step at least 4 degrees and 3 times its neighbours'), peak joint speed
  and acceleration, the loop seam (last frame against the first; counted for clips the game loops), hips / head shake, the
  collarbone's rise (shrug), arms left at rest (T/A pose), the trunk's lean, how far the body turns over the clip, and the limb
  guard's depth (anim/limb_guard.h, the shapes fitted to each build's mesh, the pose put on each build's joints as the game
  does). A score ranks them (0 = nothing found, one unit a clear defect); a table per source at the end. The rules are
  `src/anim/clip_audit.h/.cpp` (skeleton-agnostic: Rig roles), tests `tests/anim/test_audit.cpp` `[audit]`. 4.5 s for 277 clips.
- **What it found** (before -> after, mean score per source; the full tables: `build/trshot/animpol_audit_before.md`,
  `animpol_audit_after.md` in the shared tree):

  | finding | clips | before | after | fix |
  |---|---|---|---|---|
  | `sit_down` turned the body a full circle on its way down | 1 | turn 371 deg | 2 deg | new take (below) |
  | `stand_up` stepped forward with sliding feet | 1 | skate 48 cm/s, score 27.8 | 1.5 cm/s, 3.4 | new take (below) |
  | CMU files begin with a calibration T-pose frame (and 09_10 / the vacuum take with 4 / 79 empty frames: the body at the origin, the hips a metre under the floor) | all 125 CMU clips | every one popped 50 - 120 deg at frame 0; 49 of 58 runs "sank" | dropped in the BVH reader | `offline/bvh.cpp` |
  | loop seams of the action clips the game loops (time modulo the length) | 67 CMU + 20 generated | 30 - 173 deg | 0 (6 not loopable, left) | `close_loop_seam` |
  | stance feet sliding in the standing actions | CMU actions mean 8.7, generated 16.1 cm/s | | 7.4 / 13.7 | `clean_foot_skate` (slow feet only), not the walks |
  | feet 2 - 5 cm under the floor in looped actions | 33 + 33 clips | | 6 + 26 (the rest are one-shots: falls, cars) | `lift_to_floor` |
  | one- and two-frame flicks of a joint (a foot turned 175 deg for a frame) | CMU actions with a pop over 30 deg: 67 | | 22 | `remove_spikes` |

  Per source (mean score): CMU actions 31.5 -> 16.9, CMU runs 35.7 -> 27.1, generated actions 19.9 -> 18.1, the bar's 6.2 ->
  5.4; 100STYLE, the generated locomotion, the dances and the loops unchanged (not touched).
- **The cook** (`cook_main.cpp action_source`, every `--actions` / `--cmu-actions` take): flicks out -> stance feet pinned
  (`clean_foot_skate` with stances under 25 cm/s; not a clip that travels - the walks played in place: pinned, their legs
  stepped 10 - 28 deg where a pin began) -> for a clip the game loops (`clip_audit.h played_once` says which are played once:
  sit / stand / car / shot / start / stop / pivot / turn) the seam closed (the root's drift spread over the clip, the last
  1.5 s eased into frame 0; a seam over 100 deg - a joint half a turn off, st_wait, ex_yoga, look_far, st_stretch_yawn_c,
  st_wave_b, wk_wash_window - is no loop and left) and the feet lifted to the floor. The cook line is unchanged.
- **Sitting down and getting up**: made with the second generator (`C:/Users/gillis/dev/kimodo/vibe_seat.py`: the heading held
  facing forward every 5 frames, the ankles planted, the hips 0.95 m standing -> 0.55 m seated 0.30 m back), chosen by the audit
  (`sit_down` seed 11 frames 28..105, `stand_up` seed 23 frames 1..78, both with the generator's foot clean-up), converted with
  `soma_to_smplh.pl`, put in `C:/Users/gillis/dev/mocap/hy_actions` under the clips' names; the old takes in `hy_actions_old`
  (README there). The NPC engine turns the person to the seat first (`npc_people.cpp turn_to`, shortest way) - the clip no
  longer turns again. Video: `build/trshot/animpol_sit_stand_before_after.mp4` (the station diner's stools, `VIBE_TEST_RESIT=2`).
- **The animator**: the CMU lead (`character_animator.cpp action`: the first two frames of a CMU clip skipped) is 0 now - the
  cook removed those frames; skipping two real frames put a two-frame jump at every wrap of a closed loop.
- **At run time** (`vibe_animbench <asset> moves` / `slide`, before -> after): stop peak joint rate 23 -> 15 rad/s, walk reverse
  28 -> 21, strafe flip 25 -> 22, the rest within a few rad/s; the backward sprint now slides 0.11 m/s (2 %, was 0) on a changed
  CMU run; the stop's worst planted slide 0.38 -> 0.68 m/s (one frame). Turning in place, start / stop, slopes unchanged
  (procedural, not clip data).
- **Not done / open**: the locomotion clips' own skate (CMU runs 40 cm/s, 100STYLE 13 cm/s in the clip) is left to the run-time
  foot locks (the slide table: 0 - 2 % of the speed); "limb in body" is 3 - 10 cm in nearly every clip on the soldier's kit body
  (b0: the arms against a bulky vest; 0 at rest) - the run-time guard corrects it within 30 m, no cook pass was added (it
  would be one body's answer for seven builds); toes and wrists still flick 4 - 10 deg at 30 Hz in the capture (3092 small
  pops in the CMU actions); wrist twist past 75 deg in a few generated clips (walk_phone, car_in_high) and head turns past
  80 deg in car_in_low, shot_* - not clamped; the six non-loopable CMU takes should leave the standing lists; the provenance
  string of `--actions` still names the first generator for the second one's takes; nothing judged on a MetaHuman body.

## Human joint ranges (2026-12-08, agent "anim2")

The owner: "Do we have nice animations and not weird neck movements, impossible flexes etc?" - not everywhere: the audit
still found knees bent backward 17 - 33 deg, knees bent sideways 20 - 43, a head turned 143 deg against the chest (car_in_low),
heads up / down 77 / 76, a wrist twisted 145 (car_in_high), bent 89 (car_out_high), a trunk twisted 102 (shot_front), and
thousands of one-frame pops. The table, the clamp and where they run: docs/ARCHITECTURE.md "Human joint ranges, pops, the
head's look" (`src/anim/joint_limits.h`, `offline/raw_clip.h spread_pops / limit_joints`, tests `[limits]`).

- **Numbers** (`vibe_animbench <asset> audit`, mean per source; before = the asset of 2a0539c1..9542fad1; tables
  `build/trshot/anim2_audit_before.md` (old shake measure), `anim2_audit_before_newjitter.md`, `anim2_audit_after.md`):

  | source | clips | mean score | frames past a joint range % | pops (all) | shake hips / head mm (new measure) |
  |---|---:|---|---|---|---|
  | 100STYLE | 52 | 12.88 -> 11.83 | 5.4 -> 0 | 6153 -> 2362 | 0.34 / 0.48 (same) |
  | CMU runs | 58 | 22.91 -> 22.47 | 0 -> 0 | 978 -> 608 | 1.02 / 1.78 -> 1.02 / 2.01 |
  | generated actions | 48 | 16.79 -> 13.82 | 40.6 -> 0.2 | 41 -> 40 | 0.22 / 0.40 -> 0.22 / 0.45 |
  | generated loco | 22 | 16.54 -> 13.42 | 23.2 -> 0 | 144 -> 135 | 0.35 / 0.40 -> 0.35 / 0.44 |
  | CMU actions | 67 | 17.13 -> 14.70 | 21.9 -> 0 | 3104 -> 2041 | 0.29 / 0.83 (same) |
  | generated dance | 21 | 7.17 -> 5.72 | 29.1 -> 0 | 60 -> 66 | 0.33 / 0.43 -> 0.33 / 0.48 |
  | generated loops | 4 | 9.84 -> 7.06 | 46.7 -> 0 | 0 -> 0 | 0.08 / 0.17 |

  The named clips: st_wait / hy_run_start_s23 / hy_sprint_start_s23 / st_stretch_yawn_c (knee backward 18 / 33 / 30 / 17), shot_run
  / shot_walk / shot_spin (knee sideways 20 / 24 / 43), car_in_low (head 143), shot_leg (head up 77), st_mope (head down 76),
  car_in_high (wrist twist 145), car_out_high (wrist bend 89): all 0 frames past range now. shot_front's trunk "twist" of 102 is
  left in 9 % of its frames (was 23 %): the trunk is bowed 75+ deg there and its twist is not defined (the clamp fades yaw out
  toward a pitch of 90). Foot skate, the builds' feet / seats / hands / limbs (`builds` table, all 9 bodies) unchanged.
- **Shake of the shot clips** (12 - 18 mm hips / head in the old measure) was their FALL: hips and head hitting the ground in 3 - 5
  frames, smooth accelerations, no sign flipping frame to frame. With the 4th-difference measure it is 0.3 - 1.2 / 0.5 - 3 mm. Not
  smoothed (a hit has to stay crisp).
- **Pops left**: mostly feet and shins at heel strike in the runs (a 20 - 40 deg step at 30 frames a second is the motion), and
  steps next to another big step (a hit, a head whipped back - shot_run's Neck 20 deg is that, left on purpose). st_wait's
  frame at 6.0 s is broken capture (a foot spun 176 deg; now the thigh 169): no loop, should leave the standing lists.
- **Cost at run time**: 0.84 us per person (the clamp, with the quaternions out of and back into the pose).

## Calm talk (2026-12-08, agent "calm")

No clip was added or cooked. How talk plays the existing ones is calmer: one small, slow arm gesture a line at most
(`character_animator.h` `gesture_amp` / `gesture_rate` / `gesture_blend`), Nadia's gestures as a hand turn on the counter,
the bar's groups' turns 9 - 14 s with the talking loop at 0.75 x and half of `grp_listen`'s arms over it, and the standing
talkers elsewhere on `grp_talk_a` / `grp_talk_b` / `grp_listen` instead of the acted capture clips. Rules and numbers:
`engine/talk_calm.h`, docs/ARCHITECTURE.md "Calm talk"; measured with `VIBE_LOG_TALK_ARMS=<m>`.

## A take that climbs (2026-12-09, agent "anim4")
`car_in_high` / `car_out_high` (into and out of a high cab) were cooked with the wrong ground and, coming down, a root
height the generator made up (docs/ARCHITECTURE.md "Animation round 4"). Rule for any new take that goes up or down a
step, a ladder or a sill: give its name a `climb` in `tools/anim/cook_main.cpp action_source` (+1 it ends higher than it
begins, -1 lower) - the cook then takes the ground from the end that stands on it (`raw_clip.h fix_climb`) instead of
the lower ankle's middle height over the take, and for a climb down makes the hips' height again on the curve the
animator's warp has. The cook's log says "a climb up / down - moved ... onto its ground". A take that stays on one level
needs nothing.

## A new take for getting out of a high cab (2026-12-10, agent "left")
`car_out_high` was the generator's "climbing down a ladder" (both hands over the head 86 % of the take). New prompts in
`C:/Users/gillis/dev/hy-motion/vibe_prompts/left_out_high.txt` (out of the driver seat of a tall SUV, the left foot onto the
step then the road, a hand on the door frame), seeds 11 / 23 / 37 -> `vibe_out_left`; chosen `out_high_a_s23`, cut to frames
13 - 126 with `vibe_trim.sh` (the take's own door shut at the end left out - the plan shuts it, `PushShut`), copied to
`hy_actions/car_out_high.bvh` (the old take is the master's until the owner takes the new one; the new one is kept with the
round's assets). Cooked with the full line above: `fix_climb` still applies (the name), +10.6 cm onto its ground; audit score
28.0 -> 10.2. Judge a take by its numbers first: a small FK script over the BVH (hips / head / wrists / ankles per 10 % of the
take, how often a wrist is over the head) found the ladder takes at once.
