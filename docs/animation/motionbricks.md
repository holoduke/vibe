# MotionBricks (in-between motion model): test round, and in the game for the player (2026-12-10, agent "mbricks")

Status: IN THE GAME for the player's own MetaHuman body (player_mh 1 the man, 2 the woman) on foot - section 6. The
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
- **Not done (step 2)**: jumping - the model is not asked in the air (the matcher's flight and landing); vaulting (the game
  has no vault action); stairs and slopes have no own targets (the targets stand on the body's ground; the feet's ground
  fit does the rest).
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
- Vault: the game has no vault action - not done.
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
