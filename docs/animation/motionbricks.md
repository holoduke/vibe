# MotionBricks (in-between motion model): test round and integration plan (2026-12-10, agent "mbricks")

Status: TEST ROUND DONE, NOTHING IN THE GAME YET. The owner chose (2026-12-10) to use NVIDIA's MotionBricks
(github.com/NVlabs/motionbricks, model `nvidia/MotionBricks` on Hugging Face) for the player's own character, with
motion matching (src/anim) as the fallback and for all NPCs. This page holds the facts measured in the test round and
the plan for the build round. Everything of the test round lives OUTSIDE the repo in `C:/Users/gillis/dev/motionbricks`
(code, weights, sample clips, scripts, renders); videos in `build/trshot/mbricks_*.mp4`.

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
- The model reads/writes 30 joints. 28 have a canonical twin (3 spine = Spine/Spine1/Spine2, legs, arms, head, jaw,
  eyes); SOMA's second neck joint and the two hand markers (ThumbEnd, MiddleEnd) have none - a request skeleton of
  the 62 joints plus 3 virtual joints (Neck2 between Neck and Head; ThumbEnd/MiddleEnd as fixed offsets from Thumb3 /
  Middle3) fills the map.
- The rotation convention differs per joint by a CONSTANT turn (SOMA capture frame -> canonical rest frame), one
  table of 30 quaternions worked out once from the two rest poses (the same "rest-frame turns" the MetaHuman cook
  already uses). The motion-bricks.cpp decode then writes straight onto our skeleton; per frame that is 30 quaternion
  products plus FK of ~65 joints: microseconds (well under 0.01 ms; not the cost that matters).
- Moving the whole game to SOMA space would mean re-cooking every clip and the database, renaming every rig role and
  re-tuning every IK layer, for nothing the model needs (it uses no fingers, no twist joints). Recommendation: DO NOT
  convert the game to SOMA; keep the canonical skeleton as the one animation space (the other session's "don't re-rig
  the MetaHumans" stands), and convert at the model's edge only: canonical -> SOMA for the context and targets,
  SOMA -> canonical for the output (both by the one table). Old soldier/MakeHuman builds get the pose as today
  (body_push_pose), so they keep working unchanged.
- Fidelity: hands/fingers are not in the model (fingers stay from our clip/grip layers); shoulders are one SOMA
  joint pair as ours; the old soldier's proportions differ from SOMA (MB places feet for SOMA's legs) -> foot IK
  (our foot lock / ground fit) must run on top, as for any clip.

## 6. Plan for the build round (player's own character first)

Blocked first on a decision (section 8). With motion-bricks.cpp as the runtime it would be:
1. **Runtime**: motion-bricks.cpp as a vendored dependency (FetchContent of the repo + our two fixes as a patch, the
   GGML pin noted), linked as its DLL; weights (0.72 GB GGUF) in `assets/mbricks/` (git-ignored, LFS or release-only;
   the Agreement text beside them). CPU backend on a WORKER (jobs.h), 4 threads: no second Vulkan device next to the
   renderer (its own VkDevice/queue on the same GPU would contend with the frame and DLSS, and showed 1 s spikes).
2. **Planner on the worker**: keeps 0.5 - 1 s of generated motion buffered ahead; when the player's input changes
   (direction, speed, crouch, seat), it starts a new call from the frames ~0.2 s ahead (latency 40 - 80 ms + the
   buffer); the frame thread only samples the buffer (no blocking). Inputs -> target poses: a target library of our
   own clips (walk/run/crouch/idle per speed and direction, seated poses per PlayerSeat kind) placed at
   position + velocity x 0.8 s, facing as asked - the repo's "style" target placing (`placeSOMATarget` in the port's demo).
3. **Retarget**: section 5's table; the result goes through the same post layers as a motion-matching pose: foot
   lock / ground fit, then the weapon (grip, build_fit::hold, shoulder_girdle, arm_swivel), speak_body, look/aim,
   joint limits, limb guard, sway, face and fingers - unchanged, they only read the canonical pose.
4. **Fallback**: motion matching whenever MB has no buffered frames (start-up, a call late, the model files missing,
   `VIBE_NO_MBRICKS=1`), blended by the inertializer (src/anim/inertializer.h) on every switch.
5. **PlayerSeat**: a seat is a target: the seated pose of that kind at seat_pos/seat_yaw (the chair is in the target
   pose only); leaving = target a standing pose 0.4 m forward.
6. **Vault / car / ragdoll**: vault = a target over the obstacle (needs an obstacle query to place it); car entry and
   ragdoll stay on their clips/physics (MB hands back with an inertial blend).
7. **Network**: remote players keep motion matching from the replicated inputs (as today); replicating MB poses
   would cost ~65 joints x 30 Hz per player - not worth it in a first step. Nothing replicated changes -> no protocol bump.
8. **NPCs**: not this round. At 30 - 80 ms per call and ~1.5 calls/s per character, one CPU worker carries ~10
   characters; batching in the port is not faster (measured: per-request cost the same at N = 8 and 32).

## 7. AMD (the test PC's RX 9070 XT)

- TensorRT / ONNX Runtime CUDA: NVIDIA only - no.
- ONNX Runtime DirectML with the official ONNX: FAILS here (a MatMul node is rejected by DirectML, also with graph
  optimisation off).
- motion-bricks.cpp Vulkan: runs on AMD (tested on this PC's integrated Radeon: 75 ms per call); its CPU path runs on
  any x64 CPU. Not run on the 9070 XT itself this round.

## 8. Open decision for the owner (stops the build round until answered)

The owner asked for "that GitHub repo" itself, not an imitation. The repo's runtime is Python + TensorRT; it cannot be
linked into our engine. Choices:
- (A) motion-bricks.cpp (third party, not NVIDIA; Apache-2.0; runs the released weights unchanged; C API; CPU/Vulkan,
  AMD included). Cost 30 - 80 ms per call on a worker.
- (B) the released ONNX through ONNX Runtime (CUDA/TensorRT EP) in C++ - NVIDIA cards only, faster on the GPU, but
  the repo's Python pre/post-processing (encoding, decoding, endpoint correction, target placing) would have to be
  written again in C++ by us: exactly the "own re-implementation" the owner ruled out, and no AMD.
- (C) ship the Python runtime in the game - no (size, CUDA-only, a second process).
