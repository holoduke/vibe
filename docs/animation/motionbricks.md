# MotionBricks (in-between motion model): test round, and in the game for the player (2026-12-10, agent "mbricks")

Status: IN THE GAME for the player's own MetaHuman body (player_mh 1 the man, 2 the woman) on foot - section 6. Since 2026-12-11
(section 6d, the owner: "walks like a drunk") ONLY FOR THE VAULT, THE LANDING, STAIRS AND SLOPES AND SITTING DOWN by default (settings
`player_mbricks` 1; 2 = every move on foot as before): plain walking, running, strafing and turning are motion matching's again. The
owner chose (2026-12-10) NVIDIA's MotionBricks (github.com/NVlabs/motionbricks, model `nvidia/MotionBricks` on Hugging
Face), run by motion-bricks.cpp (option A of section 8), with motion matching (src/anim) as the fallback and for all
NPCs and the soldier in kit. Sections 1 - 5 and 7 are the test round's facts; the test round's own files live OUTSIDE
the repo in `C:/Users/gillis/dev/motionbricks` (videos `build/trshot/mbricks_*.mp4`).

## 1. What it is

An in-between model: given the last 4 poses (context) and 1 - 4 target poses, it writes 0.6 - 1.9 s of motion
(6 - 16 tokens of 4 frames, 30 Hz) that moves from the one to the other, with foot contacts. Longer motion = chained
calls, the last 4 frames of one being the next context. Walking, turning, crouching, vaulting and sitting are all the
SAME call: what differs is the target poses (a walk pose placed 0.8 - 1.2 m ahead; a seated pose at the chair; a pose
over the obstacle). In the repo those targets come from "styles" / "Smart Primitives" (keyframes taken from mocap
clips). The model knows no world: an obstacle or a chair exists only through the target poses.

- Model: three networks (pose transformer 136.5 M parameters, root 40.4 M, VQ decoder 12.2 M) = 189 M, FP32
  0.72 GB (GGUF) / 0.76 GB (ONNX FP32) / 0.38 GB (ONNX mixed FP16).
- Skeleton: SOMA, 77 joints + a Root: Hips, Spine1, Spine2, Chest (3 spine joints), Neck1, Neck2, Head, HeadEnd,
  Jaw, LeftEye, RightEye; per side Shoulder, Arm, ForeArm, Hand, 5 fingers (Thumb1-3 + End, Index/Middle/Ring/Pinky
  1-4 + End), Leg, Shin, Foot, ToeBase, ToeEnd. No twist joints. The MODEL uses only 30 of them: no fingers (only
  ThumbEnd and MiddleEnd, as the hand's direction), no toe ends.
- Its rotation convention is the capture one of the sample BVHs (`soma_model_rig.npz`: capture_offsets = identity);
  `standard_offsets` give the upright-T-pose frames (the convention `tools/anim/soma_to_smplh.pl` reads).

## 2. Licences (read 2026-12-10, quoted)

| part | licence | what it allows / forbids |
|---|---|---|
| code, NVlabs/motionbricks | "dual-licensed with documentation/skills/assets under the CC-BY-4.0 AND source code under Apache-2.0" | free use, ship with notices |
| weights (HF `nvidia/MotionBricks`, ONNX in the repo) | NVIDIA Open Model Agreement, release date April 2, 2026 (v. March 9, 2026) | "Works are commercially usable. You are free to create and distribute Derivative Works. NVIDIA does not claim ownership to any outputs"; grant "perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable"; redistribution: (a) give recipients a copy of the License, (b) keep the notices, (c) if a NOTICE file comes with it, a Notice file with "Licensed by NVIDIA Corporation under the NVIDIA Open Model Agreement."; ends on suing over patents/copyright of the Work or its output; export/sanctions compliance; Delaware law. Hugging Face: not gated, no sign-in. |
| sample motions (38 SOMA BVHs in `assets/motions`) | NVIDIA Sample Data Evaluation License (v. Jan. 16, 2026) | "internally ... solely to evaluate and test NVIDIA technologies"; may NOT "distribute ... or otherwise make the Sample Dataset and Derivative Works available to others"; revocable |
| TensorRT (the repo's runtime) | NVIDIA TensorRT SLA (not read in full this round) | separate packages, NVIDIA GPUs only |
| motion-bricks.cpp (LocalAI, third party, the C/C++ GGML port) | Apache-2.0; converted weights stay under the Open Model Agreement | |

So: the WEIGHTS MAY GO IN OUR RELEASE ZIP (with the Agreement's text and the notice line in THIRD_PARTY.md); no
download on first use is needed. The SAMPLE CLIPS may NOT: neither they nor anything made from them (the targets of
this test round used them - those clips are test-only). The game needs its OWN target poses: from our cooked clips
(100STYLE CC BY 4.0, CMU, our generated takes), turned into SOMA poses by the fixed table of section 5.
MetaHuman: the earlier plan (MetaHuman EULA 6(e): no testing of an AI with MetaHuman renders) is why the videos use a
plain mannequin on the canonical skeleton, not the hero's mesh. Driving a MetaHuman WITH the output is allowed (FAQ).

## 3. What ran (RTX 4080 16 GB, Ryzen 16 threads, Windows 11)

- **The official repo** has no native code: Python only (Warp, Newton, pyglet, imgui) with TensorRT 10.8 (cu12) for
  inference - NVIDIA GPUs only. It cannot run inside our C++/Vulkan engine as shipped. Its ONNX files are documented
  for "another inference library" (docs/onnx_inference.md), but the feature encoding, decoding, endpoint correction
  and the controller/primitives around them are Python in the repo.
- **motion-bricks.cpp** (C API, GGML, CPU + Vulkan; SOMA supported, parity-tested by its authors against the
  official PyTorch/ONNX): built with MSVC + Vulkan SDK after two local fixes (a missing `#include <span>` in
  `src/soma.hpp`; its pinned GGML commit no longer exists upstream - built on ggml 076861cd, the last commit before
  `ggml_mul_mat_set_prec` was pruned). Weights fetched by its `reference/fetch_soma.py` (sha256-checked) and
  converted with `scripts/convert_soma_to_gguf.py`.
- Its request takes ANY skeleton: joints, parents, a reference pose, a 30-entry map onto the model's joints and the two
  leg joints for heading - the decode puts the result on that skeleton (rotations of the 30, reference for the rest).

## 4. Cost per call (one character, one request; measured with nothing else on the GPU)

| runtime | device | per call, N = 1 (p50 / p90 / worst) | batched | memory |
|---|---|---|---|---|
| motion-bricks.cpp FP32, Vulkan | RTX 4080 | 28 - 36 / 54 - 96 / 260 ms (first call 2.2 s: pipeline build; spikes of 0.8 - 1.8 s seen when the duration changes) | N = 8: 27 ms per request (no gain) | +0.74 GB VRAM |
| motion-bricks.cpp FP32, Vulkan | AMD Radeon iGPU (this PC) | 75 / 82 / 178 ms | - | shared RAM |
| motion-bricks.cpp FP32, CPU | 4 / 8 / 16 threads | 52 / 62 / 41 ms p50; p90 77 / 172 / 52; rare 0.9 - 1.5 s stalls | N = 8: 38 ms per request | 0.72 GB RAM |
| official ONNX, ONNX Runtime CPU | 16 threads | FP32 34 ms | N = 32: 10.6 ms per request | |
| official ONNX, ONNX Runtime CUDA (no TensorRT) | RTX 4080 | FP32 29 / 66 ms; mixed FP16 13 / 15 ms | FP16 N = 8: 14 ms (1.7 ms per request), N = 32: 21 ms (0.6 ms per request) | |
| official ONNX, ONNX Runtime DirectML | RTX 4080 | fails (MatMul node rejected) | | |
| the repo's own TensorRT + CUDA graph | RTX 4090 (published, not measured here) | FP32 2.5 ms, FP16 1.3 ms | N = 32: 5.3 / 3.9 ms per batch | |

Model load 0.4 - 0.8 s. One call gives 0.6 - 1.9 s of motion, so a character needs about 1 - 2 calls a second. No
runtime that fits our engine is fast enough for the frame thread: calls go to a worker and the planner works ahead.

## 4b. Quality in the test (SOMA body -> soma_to_smplh.pl -> cook --actions -> canonical skeleton)

Videos `build/trshot/mbricks_<walk|turn_spot|turn_walk|crouch|vault|sit>.mp4` (+ `_strip.png`): left the game's
motion matching (the real controller, scripted input, flat ground; sit = the game's `sit_down` clip), right
MotionBricks retargeted, both as a plain mannequin on the canonical skeleton. Targets = sample-clip poses placed by
hand (walk 1.2 m per step; turns 90 degrees per call; the jump clip's poses at 40/60/80/100; seated pose at the chair).
`motion_metrics.pl` (raw 22-joint BVHs; the NVIDIA mocap itself as reference):

| motion | foot slide while planted cm/s (mocap) | sink cm | notes |
|---|---|---|---|
| walk | 21 (2.5) | 1.6 | natural gait and arm swing; slide is real: fixed 1.2 m targets not matched to the step phase + the endpoint correction spread over each call |
| turn on the spot | 16 (-) | 0.3 | turns as a pivot with the feet down (100 % planted) - shuffles instead of stepping |
| turn while walking | 15 | 1.8 | smooth curve, leans in; slide as walk |
| crouch | 22 (2.9) | 4.7 | crouch and crouch-walk read well; an arm rises to the head at times (comes from the target clip's pose) |
| vault | 18 (5.5) | 3.0 | best of the set: hand plant on the box, legs over, landing - something motion matching cannot do at all (the game jumps 1.45 m straight up) |
| sit | 13 (0.8) | 2.3 | walks up, turns round, sits on the seat in place |

No joint past a human range in any clip (limits 0 %), shake as mocap. In the game, foot lock/ground fit on top would
take most of the slide; the targets' placement (phase-matched, from our own clips) is the other half.

## 5. Skeleton: keep the canonical skeleton, add a fixed SOMA table at the model's edge

Question from the owner: move everything to SOMA? Facts:
- The game's animation space is the soldier's canonical 62 joints (Hips, Spine, Spine1, Spine2, Neck, Head, Jaw,
  eyes, lids, brows, Shoulder/Arm/ForeArm/Hand, 3 joints per finger, UpLeg/Leg/Foot/ToeBase). Every MetaHuman is a
  BUILD of it (`engine/mh_people.h`: 62 rows + 27 MetaHuman-only rows worked out per frame: spine_01/05, neck_02,
  twist joints, metacarpals); the motion database, all clips, rig roles and every IK layer (grip, build_fit::hold,
  shoulder_girdle, arm_swivel, limb guard, joint limits) work on it.
- The model reads/writes 30 joints. 25 have a canonical twin (3 spine = Spine/Spine1/Spine2, neck, head, jaw,
  eyes, arms, legs, toes); five have none: SOMA's second neck joint and the four hand markers (Left/Right ThumbEnd,
  MiddleEnd). The request skeleton is those 30 joints with OUR proportions; the five are made (Neck2 half way from
  Neck to Head, the markers rigid with the hand at SOMA's T-pose offsets).
- The rotation convention differs per joint by a CONSTANT turn C (world_soma = world_canonical * C), one table of 30
  quaternions (`src/anim/mbricks_table_data.inc`), measured by `tools/anim/mbricks_table.py` from 1504 frames of six
  clips that exist on both bodies (the model's output on SOMA, cooked onto the canonical skeleton by the game's own
  retarget): C is constant to 0 - 1 degree (median; the legs up to 4 - 12 degrees at the 95th percentile, where the
  cook fits the feet to the ground). Per frame that is 30 quaternion products and a 30-joint FK: microseconds.
- Moving the whole game to SOMA space would mean re-cooking every clip and the database, renaming every rig role and
  re-tuning every IK layer, for nothing the model needs (it uses no fingers, no twist joints). Recommendation: DO NOT
  convert the game to SOMA; keep the canonical skeleton as the one animation space (the other session's "don't re-rig
  the MetaHumans" stands), and convert at the model's edge only: canonical -> SOMA for the context and targets,
  SOMA -> canonical for the output (both by the one table). Old soldier/MakeHuman builds get the pose as today
  (body_push_pose), so they keep working unchanged.
- Fidelity: hands/fingers are not in the model (fingers stay from our clip/grip layers); shoulders are one SOMA
  joint pair as ours; the old soldier's proportions differ from SOMA (MB places feet for SOMA's legs) -> foot IK
  (our foot lock / ground fit) must run on top, as for any clip.

## 6. In the game: the player's own body (built 2026-12-10)

**Who**: the local player's MetaHuman body (player_mh 1 the man, 2 the woman) on foot and on the ground. Motion
matching keeps the soldier in kit, every NPC, remote players, the air, water, seats of cars, clips (sitting down
by a clip, getting into a car), lying and dying - and it keeps RUNNING under the model's pose all the time, so it takes
over in a blend whenever the model has nothing (`VIBE_NO_MBRICKS=1`: never the model).

**Code**:
- `src/anim/mbricks_planner.{h,cpp}` - the planner. A buffer of the model's motion (30 Hz, the request skeleton) ahead
  of the clock. The frame thread only samples it (a few microseconds) and asks for a new call when less than 0.4 s is
  buffered or the wish changed (pace by 0.6 m/s, way by 20 degrees, the facing by 20 - 35 degrees, crouch, a seat). A
  call continues the buffer from 0.12 s ahead of now (its last 4 frames are the context) - or, cold, from the pose on
  screen. The calls run on the planner's OWN worker thread (normal priority: under the frame thread, the job workers and
  Jolt's three) with GGML's thread pool of `min(4, cores / 4)` threads (`VIBE_MBRICKS_THREADS`); nothing waits on a
  call. When "now" is not in the buffer the weight goes out in 0.12 s; when it is, it comes in over 0.25 s.
- Targets, the repo's way (its "styles": poses of clips, placed ahead): 4-frame windows cut every 0.4 s from OUR
  cooked clips - the motion database's plain locomotion, crouch and idle takes (`Neutral_*`, `Crouched_*`, `cmu_*`,
  `hy_*`: 100STYLE's character styles left out, their arms came through), ~3200 windows - and one seated window per
  seat kind (`sit_idle` chair, `bar_sit` stool). The one whose pace and direction (in the facing's frame) is nearest
  the wish, crouched or not, standing still preferred when the wish is still; its frame-0 hips placed 1.0 s ahead on
  the wish (the repo's demo: 0.8), facing the body's facing. Moving, the call may only take 8 - 10 tokens (0.9 - 1.1 s)
  so it arrives when the body does. A seat: the seated window on the seat's place and way; leaving: a standing window
  0.45 m in front of it. NVIDIA's sample clips are not used anywhere.
- `src/anim/mbricks_model.{h,cpp}` - motion-bricks.cpp's C API (load, the request skeleton, one call).
- `src/anim/mbricks_table.{h,cpp}` + `mbricks_table_data.inc` - section 5's table; `to_request` / `to_canonical`.
- `src/anim/mbricks_hook.{h,cpp}` + `CharacterAnimationInput::base_override` - the animator's one hook: right after the
  matcher (lower_body) the override's 25 joints replace the matcher's by the weight; then everything as before (crouch
  depth, lean, aim, look, feet: foot lock and ground fit on the MODEL's foot contacts, arms on the weapon, hands, face,
  fingers, speak body, sway, limb guard, joint limits). While it holds the body the matcher's orientation and stride
  warps are let go and turning in place is the model's.
- `src/engine/vk_engine/player/mbricks_player.{h,cpp}` - the glue: who may (above), the planner made on first need
  (not at start-up: the model then loads and makes one warm-up call on the worker while the matcher has the body),
  `VIBE_LOG_MBRICKS=1` (a line a second: weight, buffered seconds, call times, the frame thread's cost), the test
  script `VIBE_TEST_MBRICKS=<frame>`. Hook points: `player_body.cpp` (before the pose job), `tps.cpp` (the script's keys).
- **Response to the controls** (the owner: "also for our walking: strafe, jump etc."; measured offline with the game's
  own controller, animator and planner, the real model, synchronous calls of 45 - 80 ms; the body's hips moving within 45
  degrees of the new way after the key): motion matching alone 0 / 33 / 33 / 67 ms for a start / a sudden strafe / a
  backpedal / a stop; the model alone (re-planning from its buffer) 0 / 300 / 267 / 33 ms - its buffer holds the old wish
  for the call's time plus the lead, and its new motion starts from that old motion. So the planner hands a SHARP change
  (a new way by more than 60 degrees, a start, a stop) to the matcher at once (`hold_`; `PlannerStats::handovers`), throws
  the buffer away and starts the next call from the pose on screen; the model's motion comes back, blended, when that
  call has started: 0 / 100 / 100 / 133 ms. In the game the calls are slower (45 - 250 ms on a busy PC) - the matcher
  has the body for that long after a sharp change, so the response stays the matcher's; gentle changes (a curve, a
  change of pace) stay the model's (it re-plans within 0.2 s). The honest split: the model for steady locomotion in
  every direction, curves, starts and stops once settled, turning, crouching and the seats; the matcher for the first
  0.1 - 0.3 s of every sharp change, the air, water and everything else it had before.
- **Step 2** (jumping, vaulting, stairs and slopes, the response in the game): section 6c.
- **On a seat** (state/player_seat.h, the "sit" work's `PlayerSeat`; `src/engine/vk_engine/player/seat_body.{h,cpp}`, tests
  `[seatbody]`): the body side for the local player (player_body.cpp) and every remote player (net/multiplayer.cpp,
  `seat_from_net`), WITH OR WITHOUT the model - the NPC world's own seated paths. A chair or a bar stool: walking up is
  locomotion; the `sit_down` clip over phase 0.6 - 1 with the hips carried to the seat (motion warping); seated, the loop
  (`sit_idle` on a chair, `bar_sit` on a stool with the feet on its ring: action_feet_up); getting up, `stand_up` over the
  first 60 % of leave_phase from the seat. A sunbed or a towel: the lying pose (engine/lying_pose.h, as the beach's people
  lie), the body's frame blended from standing to lying as `seat_choice.h down()` goes, the limb guard's bed boxes and
  settled arms. Seated or lying the hands are empty. The eye follows the posed head (`seat_pose_eye`: first person then
  shows the seated body). With MotionBricks on (the local player, the model warm: `mbricks_player::drives_seat`) the
  approach and the sitting down on a chair or a stool are the model's - its target is the seated pose ON the seat - and
  the seated loop and getting up the clips' (the switch is the animator's inertialised one). Lying is not the model's
  (no lying targets). Remote players: always the clips and the lying pose (they are on motion matching).
- Vault: since step 2 (section 6c) the game has one, and the model has the body over the box.
- Network: unchanged. Remote players see the player as before (motion matching from the replicated state); nothing
  replicated changed, no protocol bump.
- Build: CMakeLists.txt "MotionBricks" (FetchContent, pins and the fix: `third_party/motionbricks_cpp/README.md`);
  CPU only; static in vibe.exe.
- Weights: `assets/mbricks/` (0.72 GB, git-ignored): `tools/anim/mbricks_weights.sh` fetches and converts them; a
  release ships the folder (`tools/release/stage.sh`) with the licence text and the NOTICE line. Not in git and not in
  LFS: 0.72 GB a version would eat the LFS quota (the MetaHuman cooks already take ~280 MB each) for a file anyone can
  fetch from NVIDIA's own pinned revision with checked hashes. Missing weights: one log line, motion matching.
- First person: the model's LEGS only (`mbricks_player.cpp`). With its whole body the trunk leans, turns with the
  steps and sits up to 0.3 m off the body's origin, and in first person the camera is at the eye: the first run showed
  the sweater's collar and a trouser leg across the picture. The matcher's hips, trunk, head and arms keep the chest
  under the camera as before; the model's legs step under them (the hook: no hips in the mask = legs only, turning in
  place and the crouch's depth stay the matcher's). Third person: the whole body.
- **Measured** (2026-12-10, RTX 4080 + 16-thread Ryzen, the mall's car park: traffic, people, the nav thread; 1280 x 720
  with a picture every 3rd frame): load on first need 0.33 s (model + 3183 target windows) + warm-up call 0.21 s, on the
  worker; calls in the game 45 - 110 ms typical (offline 45 - 60 ms), the first few 190 - 275 ms and two of 53 at
  0.8 / 1.4 s - a slow call never stalls the frame (the buffer had 0.5 - 1.9 s; it ran dry 5 times in the first second
  after the load, before the lead grew - `lead()` now follows the calls); ~1.7 calls a second; frame thread 1 - 8 us a
  frame (40 us at most); 0.75 GB RAM, no video memory. Frame time with it on and off in the same run: 7.1 - 7.4 ms
  mean either way, `+physics` 0.08 ms both; the job workers' NPC sections (`+pose-npc` 2.26 -> 2.41 ms third person,
  2.66 -> 3.12 first person, different spots of the car park) a little up while GGML's 4 threads run. The AMD test PC
  (garage430): the same runtime (offline harness, CPU) 50 - 53 ms a call with a game running there - it needs no GPU,
  so the card does not matter.
- Known flaws: the VIBE_TEST_MBRICKS script's seat is a place, not a chair (the body sits on air there; real seats: VIBE_TEST_SIT);
  the model's feet slide more than the capture (foot lock takes much of it in the game, not all); the model knows no
  obstacles or slopes (targets are placed on the body's ground; the feet's ground fit does the rest).
- Tests `[mbricks]` (vibe_anim_tests): the table's shape, canonical -> model -> canonical gives the pose back in any
  body frame, the planner's blend in / fall back / back in / out with a stand-in model.

## 6c. Step 2: jumping, vaulting, stairs and slopes, the response in the game (2026-12-11, agent "mbricks2")

The owner: "the new motion system should also be for our walking animations: strafe, jump etc." Step 1 gave the model
the player's walking; step 2 the rest of moving on foot. The model is used as released and as the repo uses it (target
poses cut from clips, placed where the body must be); what it cannot do is said so.

- **Jumping** (the game's jump: `game/player.cpp`, 8.5 m/s up, gravity 25: 1.45 m, 0.68 s in the air; a double jump).
  The model has no air control and no physics: a call takes 45 - 250 ms in the game and writes 0.6 s at least, and the
  take-off happens on the frame the key is pressed - so the TAKE-OFF and the FLIGHT stay the matcher's (its air pose is
  scrubbed by the controller's vertical speed: anim/airborne.h - the physics-driven air pose). The LANDING is the
  model's: `Planner::request_landing` asks for it 0.5 s before the predicted touchdown (player_body.cpp works out the
  time to contact, the place and the speed there from the controller's velocity and gravity and the ground at that
  place), with the pose on screen moved to the touchdown point and falling at the touchdown speed as the context, and a
  target that READS THE FALL: under 10.5 m/s down (the game's own jump lands at 8.5; a drop under about 2.2 m) the run
  or the stand as wished; from 10.5 m/s the deepest pose of a landing clip of our own (`land_hard`: knees bent, hands
  low); from 14 m/s (about 4 m) a crouch. Faster than 3 m/s over the ground the landing runs on (the matcher's own rule).
  Its motion begins at the touchdown, so the model has the body from the first frames on the ground (before: the matcher
  for 50 - 250 ms after every landing while a cold call ran). The animator's landing dip by the impact comes on top.
- **Vaulting**: the game had no vault. `game/vault.h` (pure, tests `[vault]`): running at a level box whose top is
  0.50 - 1.20 m over the feet (0.60 until the check of 2026-12-11: the plaza's "0.75 m" planters stand on 0.20 m paving,
  0.55 m over the feet - under the minimum, so the body stopped dead at them; `VIBE_LOG_VAULT=1` says why a vault did
  not begin) and that is under 1.5 m deep, standing on the ground, with the sprint key held or jump
  pressed, the way over and beyond it clear, its near face 1.6 - 6.0 m ahead: the body goes over on a fixed path (on at
  its pace, 2.5 - 6.8 m/s - slowed so that it reaches the box's middle no sooner than 0.85 s on; the feet rise over a
  quarter of a second at least to the top + 8 cm while the body is over the box, come down as smoothly, the run goes on
  at the same pace). The camera follows the path; collision is off while it lasts (checked clear when it began). A box
  closer than 1.6 m is jumped as before. `VIBE_NO_VAULT=1`: never.
  The MODEL gets the vault's targets, the repo's way for its vault (poses of a vault clip placed over the obstacle):
  `Planner::request_vault_key` - (1) the clip's CROSSING pose (found in the clip: the frame its lower foot is highest - a
  hand on the top, the legs swung over) over the box's middle at the moment the path is there, its hips raised or
  lowered so that the clip's lower ankle is 0.35 m over the box's top (0.15 m let the in-between pass 1 - 16 cm into
  the top, offline); (2) the clip's run-on pose 0.7 s later on the far side. Two chained calls (a call writes 0.6 - 1.9 s
  - why the crossing is at least 0.85 s off). The call's length is chosen so its LAST 4 frames are the target (taken as
  its end, the crossing pose came 0.1 - 0.2 s early and the feet went through the box). The clip: a text-to-motion take
  of our own (HY-Motion, `speed_vault` seed 37 of `C:/Users/gillis/dev/hy-motion/vibe_prompts/vault2.txt`: "a person runs
  forward, plants the right hand on a waist-high railing, swings both legs over it to the left side ... lands on the other
  side and keeps running"; NVIDIA's sample vault clip may not be shipped; 12 takes of 6 wordings were made, most leapt or
  climbed a wall of their own imagining - feet at 1.8 - 2.5 m). A generated take touches nothing: the right hand is near
  the top while the legs pass but moves with the body - there is no hand plant to lock.
- **The target clips' asset**: `assets/character/mbricks_targets.qanim` (60 KB: `vault` and `land_hard`, cooked onto the
  canonical skeleton like every clip; tracked in git, so a release ships it). Cooked alone:
  `vibe_animcook - assets/character/soldier_fp.qchar assets/character/mbricks_targets.qanim --actions C:/Users/gillis/dev/mocap/mbricks_targets`
  ("-" for the 100STYLE dir: no capture set - new in cook_main.cpp; both are "played once" in clip_audit.cpp, no loop
  seam), so the game's 39 MB set is not cooked again for two clips. The planner loads it on its worker with the model;
  missing, there is no vault motion and no hard landing (one log line).
- **Stairs and slopes**: a target stands on the ground under IT (`Planner::ground_at`: followed from the feet in steps of
  0.3 m, each at most a riser of 0.45 m over or under the one before - terrain, a box, a tread - so a flight is climbed,
  a wall is not a floor and a ledge is not walked off: offline the model dived head first off a 2.6 m ledge toward a
  target on the ground below before that rule), BUT at most 0.35 m over or under the ground of the call's context
  (`kGroundStep`; the second game run, on the beach stairway at a run: the target 1 s ahead was 2.3 m lower or higher and
  the model DIVED down the flight and crawled up it, the body flat over the treads - it does not know stairs; fixed after
  that run, checked offline only: a run up 40 treads leans the trunk 21 degrees on average (the matcher 8), 49 at the
  95th percentile, no longer flat). On a long flight the model's own world then lags the body's height; the feet's ground fit
  (on the model's contacts) puts each foot on its tread. The HIPS are held within 0.12 m under / 0.10 m over the
  matcher's height while walking (`BaseOverride::hips_below/above`, the hook; free in a vault, a landing, crouched, on a
  seat): on stairs the model's hips sank 0.3 - 0.4 m under the matcher's and its feet went 10 - 29 cm into the treads.
- **The model's floor is y = 0** (2026-12-11, agent "mbcheck", `Planner::floor_at`): the model reads the root's height as
  height over ITS floor. The planner's world was fixed at the body's height where it was made, and the target's ground
  may move only kGroundStep a call, so on a long flight or slope the model's world fell metres behind the body: running
  down the beach stairway in the game (run 1 of the check, `mbcheck_r1_stairs_before_fix.mp4`) the context and the
  targets were up to 7 m over the model's floor and the body went head over heels down the flight, crawled up the slope
  beside it, and kept tumbling on the flat sand and even standing still (its own tumbling was the next context). Every
  call now moves the planner's world (origin, buffer, last ground) so that the context's ground is 0 - a landing: the
  ground it lands on; a vault: the ground it began on. Offline (`mb_stairs`, scratch: the game's controller, animator
  and planner, the real model on its worker stepped in real time, 60 treads of 0.20 / 0.35 m at a run): trunk tilt from
  upright down the flight mean 49 / max 165 degrees before, 14.6 / 48 after (284 -> 9 frames of 660 past 45 degrees);
  up the flight 13.2 / 39 after.
- **Step 1's flaws**: (a) THE ARM LIFTING was the targets and the in-between: the generated runs and sprints (`hy_*`) pump
  the upper arm 100 - 115 degrees from hanging; a window cut there put an arm at shoulder height into the target, and on a
  strafe at the run (4 m/s sideways, faster than any side-step target, 2.2 m/s) the model's in-between swung both arms to
  110 - 150 degrees, over the head. Now windows with an upper arm over 65 degrees are left out (100 of 3183) and the
  model's output holds an upper arm at most 75 degrees from hanging outside a vault or a seat (the arm guard in `tick`,
  turned down in its own swing plane). Offline: the strafe's highest hand over the shoulder 50 -> 22 cm, arm 150 -> 90
  degrees in the final pose. (b) FOOT SLIDE: not changed by its own fix (see the table; the vault and the jump slide less
  than the matcher, the stairs and the fall a little more). (c) SEATS in a real game run: below.
- Offline numbers (`mb_sim2`, scratch: the game's controller, animator and planner with the real model, synchronous
  calls; joint heights are ankles; videos `build/trshot/mbricks2_<vault|vault2|jump|fall|stairs>.mp4`, left motion
  matching, right MotionBricks):

  | scene | foot slide planted cm/s (matcher / model) | lowest ankle over the box cm | other |
  |---|---|---|---|
  | sprint at a 1.0 m wall, 0.4 m deep (vault) | 18.1 / 10.5 | +7.7 / +16.0 | |
  | run + jump at a 0.7 m box, 0.8 m deep (vault) | 14.1 / 19.6 | +7.2 / +7.4 | |
  | a standing and a running jump | 16.4 / 15.2 | | landings asked 0.49 s before touchdown, impact 8.6 m/s: the wish |
  | walking off a 2.6 m ledge | 17.5 / 21.3 | | impact 11.4 m/s: the landing clip's deep pose; sink 1.2 / 0.5 cm |
  | 12 treads up and down at a walk | 27.9 / 37.3 | into a tread at worst -21.5 / -23.5 | sink mean 1.6 / 1.8 cm; trunk lean mean 5.1 / 5.2 degrees |
  | a run up 40 treads | 16.1 / 29.1 | -21.5 / -35.5 | trunk lean mean 8.3 / 20.7, p95 20.7 / 48.8 degrees |
  | run, strafe right, backpedal | 22.3 / 19.3 | | hand over the shoulder at most -6 / +22 cm |

- **In the game** (two runs, RTX 4080 + 16-thread Ryzen, other agents building at the same time; `VIBE_TEST_MBRICKS2=<f>,mall`
  with `VIBE_LOG_MBRICKS_HIPS`; the test steps the game 1/60 s a frame while the PC drew 8 - 10 frames a second with a
  picture every 3rd - 4th frame, so the matcher's answer is in frames as in play, but the model's calls look faster than
  they are). Videos `build/trshot/mbricks2_game_<seat|moves_jumps|stairs_before_fix|no_vault>.mp4`.
  - RESPONSE (wish to the drawn hips moving within 45 degrees of the new way, the hand-over to the matcher included):
    start 0 - 33 ms, sudden strafe 100 ms (forward -> right) and 167 ms (right -> back, 90 degrees), backpedal (180
    degrees) 183 ms, stop 67 - 133 ms (offline step 1: 0 / 100 / 100 / 133). Every sharp change was a hand-over (13 in
    run 2); the model's weight came back within 0.2 - 0.3 s of game time.
  - CALLS: 40 - 70 ms typical, mean 66 ms, the first few 130 - 460 ms; the frame thread 2 - 8 us, 30 - 55 us on a hand-over
    frame; no buffer ran dry in run 1, 7 times in run 2 (all in the first seconds after the load, before the lead grew).
  - A SEAT (`VIBE_TEST_SIT=<f>,chair`): a real bench on the shopping centre's plaza - walked up, turned and sat by the
    model, the seated loop and getting up the clips'; reads right from behind (third person).
  - JUMPS: a standing and a running jump on the plaza - the matcher's flight, the model's landing (2 landings asked for
    0.49 s before touchdown, weight back to 1 within 0.2 s).
  - STAIRS: run 2 showed the dive (above) - fixed after it, not run again (the two-runs rule).
  - VAULT: NOT SEEN IN THE GAME. Run 2's sprint at the plaza's 0.75 m planter began 1.9 m from it (the script's earlier
    moves were stopped by a bench), and the vault then also needed 2.5 m/s within 0.3 m: no vault, the body stopped at the
    planter. Since then a vault begins only once the body runs at 2.5 m/s (not by raising a slow pace to it). The vault is
    verified offline (unit tests `[vault]`, the videos) only.

## 6d. "Walks like a drunk": plain locomotion back to motion matching, a policy table (2026-12-11, agent "mbfix")

The owner: "my character walks like a drunk now. Legs are flying and erratic movements. Strafing and just walking is weird."

- **Measured** offline (`mb_walk`, scratch: the game's controller and TWO `CharacterAnimator`s fed the same input, one on motion
  matching alone, one with the planner and the real model on its worker; the body faces the camera's yaw with a small mouse
  wander all the time; the calls' results held back 60 - 120 ms of simulated time, 5 % at 250 ms - the game's measured call
  times; flat ground, 60 Hz; 13 segments of 7 s). Columns: foot slide while planted (cm/s; toe within 7 cm of the ground and
  under 1 m/s), hips high-frequency (the hips minus their centred 0.2 s mean: RMS / max, cm), trunk tilt (Hips -> Head from
  vertical: mean +- sd, degrees; the "drunk" sway), ankle acceleration p99 (m/s^2), leg joint change per frame p99 (degrees).
  MM = motion matching, MB = MotionBricks as it was (the planner of 6c):

  | motion | slide MM / MB | hips HF RMS / max MM | MB | trunk tilt MM | MB | ankle acc p99 MM / MB | leg deg/frame p99 MM / MB |
  |---|---|---|---|---|---|---|---|
  | walk 1.8 m/s | 18.6 / 18.8 | 0.64 / 1.7 | 0.83 / 2.0 | 10.4 +- 3.1 | 9.6 +- 3.6 | 181 / 112 | 10.0 / 8.7 |
  | jog 2.8 m/s | 24.5 / 32.2 | 1.44 / 5.4 | 1.40 / 9.5 | 10.6 +- 5.8 | 7.7 +- 5.1 | 214 / 144 | 9.9 / 13.4 |
  | run 4 m/s | 27.8 / 25.7 | 1.68 / 4.2 | 2.30 / 13.6 | 8.4 +- 7.1 | 12.7 +- 7.2 | 268 / 141 | 19.5 / 14.9 |
  | strafe right, walk | 15.0 / 30.4 | 0.64 / 2.7 | 1.30 / 13.3 | 6.2 +- 1.5 | 6.9 +- 6.9 | 148 / 135 | 15.3 / 13.5 |
  | strafe left, run | 32.1 / 32.6 | 1.67 / 4.4 | 1.38 / 5.6 | 5.9 +- 5.6 | 15.6 +- 6.6 | 232 / 172 | 17.4 / 13.3 |
  | diagonal fwd-right, run | 29.3 / 37.4 | 1.72 / 4.6 | 1.75 / 16.2 | 7.7 +- 6.2 | 17.5 +- 7.8 | 275 / 230 | 17.8 / 15.1 |
  | diagonal back-left, walk | 17.0 / 32.5 | 0.70 / 3.2 | 1.66 / 10.0 | 6.3 +- 1.3 | 10.5 +- 6.4 | 177 / 129 | 14.3 / 10.9 |
  | backpedal, walk | 31.0 / 24.8 | 1.34 / 2.5 | 1.10 / 6.4 | 7.7 +- 3.0 | 7.9 +- 2.5 | 168 / 95 | 11.2 / 9.4 |
  | backpedal, run | 31.1 / 32.5 | 1.81 / 5.8 | 1.67 / 5.6 | 6.6 +- 1.9 | 8.3 +- 3.7 | 263 / 199 | 14.3 / 17.1 |
  | walk, mouse turning 40 deg/s | 27.6 / 32.3 | 1.31 / 3.6 | 1.75 / 6.0 | 11.1 +- 2.8 | 15.8 +- 8.5 | 177 / 153 | 18.5 / 12.2 |
  | run, mouse sweeping +-25 deg | 27.6 / 32.6 | 1.53 / 4.7 | 2.40 / 8.7 | 10.9 +- 5.6 | 23.0 +- 10.0 | 266 / 226 | 18.1 / 15.1 |
  | stop - go, walk | 15.7 / 22.1 | 1.09 / 3.3 | 2.16 / 9.0 | 10.3 +- 6.7 | 14.3 +- 13.8 | 285 / 240 | 23.0 / 20.4 |
  | strafe right, camera sweeping | 14.7 / 32.7 | 0.60 / 2.2 | 0.99 / 4.4 | 6.5 +- 1.7 | 12.8 +- 7.0 | 176 / 126 | 13.2 / 10.6 |

  Calls 1.4 - 2.3 a second; hand-overs to the matcher 8.6 - 17 a minute (a start and a stop a segment; stop-go 77 a minute) - so
  the ">60 degree hand-over firing constantly" suspicion was wrong for these moves. The model's LEGS swing smoother than the
  matcher's (ankle acceleration lower everywhere) - but the BODY does not: the trunk leans and sways 1.5 - 3x as much on every
  sideways, diagonal, turning or stop-go move (the drunk look), the hips jump 2 - 4x as much (max), and the feet slide up to
  twice as much sideways. The offline video `mbfix_strafe_run.mp4` shows it: knees kicked high and a leg flung back on a strafe
  where the matcher steps compactly. With NO latency at all (synchronous calls) the tilt and the sideways slide stay the same: they
  are the model's in-between toward our targets (the side-step windows go up to 2.2 m/s; the run strafes at 4), not the seams.
- **Causes found and fixed** (they hold for every move the model still has):
  1. A LATE CALL WAS SPLICED AS A JUMP. A call continues the buffer from `lead()` ahead of now (1.5 x the calls lately, at least
     0.12 s); a call slower than that (in the game 45 - 250 ms, spikes to 460 ms; on this busy PC 0.4 - 1.5 s) landed with its start
     behind the clock, and the shown pose jumped from the old motion's frame to the new one's - in the real-time run on the busy
     PC the ankles reached 40 m/s and 2700 m/s^2 in a frame (the matcher: 13 m/s, 600) and the hips jumped 18 cm. Now the old buffer
     is kept and the late call's motion is crossfaded in over 0.2 s (`Planner::splice` / `sample`, `kXfade`; `PlannerStats::late_splices`;
     test "a call that lands late is crossfaded in, never a jump": 70 degrees in a frame before, under 20 after).
  2. A HAND-OVER FROZE THE LEGS. On a sharp change (start, stop, a new way over 60 degrees) the buffer was thrown away and the
     weight went out in 0.12 s from the LAST pose made - a frozen pose blended over the moving matcher: the legs stopped mid-stride
     and snapped. Now the buffer is still sampled while the weight goes out (also into the air), the next call starts from the pose
     on screen by a flag (`cold_next_`), and the way out takes 0.2 s.
  3. NOT A CAUSE (checked): the model's output frame 0 IS the context's last pose (motion-bricks.cpp writes `4 x tokens - 6` frames
     from its feature frame 3, start- and end-corrected), so the splice's timing was right; re-plans on mouse noise (1.4 - 2.3 calls a
     second, the 20 degree facing rule) are not frequent enough to matter; the hand-over is not firing on strafes and camera turns.
- **The policy** (`src/anim/mbricks_policy.h`: ONE table `kPolicy`, a state classifier and a 0.6 s gate; settings key
  `player_mbricks`: 0 never, 1 selective (the default), 2 every move on foot; `VIBE_NO_MBRICKS=1` = 0): plain walking, running,
  strafing, backpedalling, turning, standing and crouching are motion matching's; the model has the VAULT (the matcher has none),
  the LANDING (asked 0.5 s before touchdown, kept 0.9 s after it; only when the landing was asked for this flight) and WALKING UP
  TO A SEAT AND SITTING DOWN, and STAIRS AND STEEP SLOPES (the ground 0.6 m ahead on the wish more than 0.12 m over or under the
  ground under the feet) - the owner's choice (motion matching on LaFAN1 is the base for walking, jogging, strafing, turns, starts,
  stops and jumps; the model only on top for these four), though step 2's own numbers have the model's feet sliding more on a
  flight (37 vs 28 cm/s) and the trunk leaning 2.5x on a run up one; the hips band and the feet's ground fit hold it. The gate
  keeps the model 0.6 s after the last frame that wanted it (a landing between two flights). With LaFAN1 cooked the planner's
  target windows also come from the `lafan_*` clips, LaFAN1's aimed takes (`kTagArmed`) left out. The model is still loaded on the first frame on
  foot (`PlannerInput::preload`), so it is warm for the first vault, landing or seat. A change between the two is the planner's
  blend (in 0.25 s, out 0.2 s). Tests `[mbricks]`: the table, the classifier, the gate.
- **Videos** (`build/trshot/`): offline side by side, motion matching (now the default for these) left, the model as it was right:
  `mbfix_<walk|strafe_run|diag_run|turn_walk|sweep_run|stopgo>.mp4` (+ `_strip.png`); in the game (real time, screen recorded):
  `mbfix_game_side.mp4` (VIBE_TEST_MBRICKS2=600,walk, VIBE_TEST_REALTIME=1; left the selective pass, right the pass with every move on the
  model; the place, the plaza at x 1328 z 1692, is inside the shopping centre since its move that day: both passes bump into
  its shelves and a wall, the selective one mostly stands at a wall - a weak comparison; the offline videos are the measured one).
  In that run (RTX 4080, other agents compiling: calls 60 - 1025 ms, mean 240) the selective passes asked the model only for the
  two landings (state Landing, weight 1, then back to the matcher), no call while walking; the hips' high-frequency part 2.2 cm
  RMS selective vs 3.2 with every move on the model.

## 7. AMD (the test PC's RX 9070 XT)

- TensorRT / ONNX Runtime CUDA: NVIDIA only - no.
- ONNX Runtime DirectML with the official ONNX: FAILS here (a MatMul node is rejected by DirectML, also with graph
  optimisation off).
- motion-bricks.cpp Vulkan: runs on AMD (tested on this PC's integrated Radeon: 75 ms per call); its CPU path runs on
  any x64 CPU. Not run on the 9070 XT itself this round.

## 8. The decision (2026-12-10)

The repo's own runtime (Python + TensorRT, NVIDIA only) cannot be linked into the engine. The owner chose option A:
the released NVIDIA weights unchanged, through motion-bricks.cpp (third party, Apache-2.0) on a CPU worker, the
canonical skeleton kept with the fixed table at the model's edge. Not chosen: (B) the ONNX files through ONNX Runtime
CUDA/TensorRT (NVIDIA only, and the repo's Python encoding/decoding/target placing written again by us); (C) shipping
the Python runtime.
