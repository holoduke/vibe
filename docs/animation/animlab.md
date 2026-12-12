# The animation lab

A quick test version of the game for the player's animation (2026-12-12, agent "animlab"). It is the real game - the
same `vibe.exe`, renderer, player controller, motion matcher, MotionBricks and IK - started on a floor of its own over
the sea, with the open world's people, traffic and place models left out. On it the player walks, runs, turns, strafes,
aims and shoots by hand or by script, and the numbers a viewer judges a gait by are measured live and written down.

## Starting it

```
vibe.exe --animlab                       the lab, played by hand (or: VIBE_ANIMLAB=1)
vibe.exe --animlab all                   every scenario once, one after the other (or: VIBE_ANIMLAB=all)
vibe.exe --animlab walk,turn180,stairs   those scenarios
```

Unattended, with strips (and mp4 / gif when ffmpeg is on the PATH):

```
bash tools/anim/animlab.sh animlab all [BUILD=<your build>]
```

The one-line `run.sh` recipe (any cfg as `build/trshot/animlab.cfg`, e.g. a copy of `vibe_settings.cfg`):

```
bash tools/dev/run.sh animlab 16000 VIBE_ANIMLAB=all VIBE_ANIMLAB_CAPTURE=1 VIBE_SHOT_CLOCK=1
```

A timed run (`--frames`, as run.sh starts it) ends by itself once the list is done: its picture (`build/trshot/animlab.png`)
is the overlay with every scenario's numbers. A lab run never saves the settings (`settings.cpp`: `VIBE_ANIMLAB` is a test
run's hook), so the player's own place and options are untouched.

### What is left out, and the start-up

`main.cpp` calls `animlab_preset_env()` (`vk_engine/player/animlab.cpp`): it sets `VIBE_NO_NPC`, `VIBE_NO_PLACE_PACKAGES`,
`VIBE_NO_BEACH`, `VIBE_NO_QUARRY`, `VIBE_NO_SHARKS`, `VIBE_NO_MINIGAMES`, `VIBE_NO_GARDEN`, `VIBE_NO_LANDMARKS`,
`VIBE_NO_WORLD_VEG`, `VIBE_NO_CROWD`, `VIBE_NO_COMMUTE`, `VIBE_NO_MORE_JEEPS`, `VIBE_NO_ROCK_FORMATIONS`, `VIBE_NO_NET`
(each only when unset; a hook read before `main` - a namespace-scope `static const`, e.g. `VIBE_NO_OBJECTS` - cannot be set this way). **Only switches that leave the ground and the roads as they are**: a switch that
changes the ground (`VIBE_NO_TRACK`, `VIBE_NO_POWER`, `VIBE_NO_AIRFIELD` ... are read by `highway.cpp`) makes the region
and road caches be built again - a slower start, not a faster one. Of the cars only the player's own jeep is loaded
(`jeep.cpp jeep_load` returns nothing else in the lab - every caller already copes with a car that did not load): the
others cost 4 s. The terrain, the textures and the device are still made as in the game: they are what the start-up's `[boot]` lines show it waits for. Measured: see "Start-up" below.

## The floor

Laid out in `src/game/animlab_layout.h` (lab coordinates: the floor's top at y 0, x east, z south; yaw 0 faces -z):

| what | where |
|---|---|
| floor | 80 x 80 m, a metre grid (every fifth line wider), a rail 1.1 m high round the edge |
| 10 deg ramp | z -32 .. -27: up along +x over 10 m, 4 m level, down 10 m |
| 20 deg ramp | z -22 .. -17: up 8 m, 4 m level, down 8 m |
| stairs | z -12 .. -7: ten steps of 17 x 30 cm up from x 0, a 3 m landing, nine down |
| dummies | a post, a body, a head: 5, 15 and 30 m in front of the firing spot (25, 34) |

The engine lays it out in `animlab_build_world` (called in `init_world`): meshes drawn as the castle's parts are, collider
boxes in `world_.aabbs`, the ramps as sloping pads (`drive_pads_`: the walker's floor, the feet's ground and Jolt's
triangles all read them). Under a ramp's surface the colliders are 0.5 m slices whose tops stay 6 cm below the slope: a
wall from the side, never a lip under the feet. Where: the first of a few candidate places over the sea (else the lowest),
the floor 5 m over the sea or the ground; `VIBE_ANIMLAB_AT=<x>,<y>,<z>` puts it elsewhere. The light is midday, no weather
(the lab's first frame sets it; not saved).

## Keys

| key | |
|---|---|
| WASD / left stick, Shift, right mouse, left mouse, T | as in the game: move, sprint, aim, fire, first / third person |
| F4 | the help lines on / off |
| F5 | camera: the game's (over the shoulder) -> side -> top -> orbit |
| F6 | the next scenario (Shift+F6: all of them) |
| F7 | stop the scenario, reset the numbers (free play measures from here) |
| F8 | capture on / off (strips of the next scenarios; the picture write stalls an interactive frame) |

The overlay (top right) shows the scenario and its time, the clip playing, the camera, and the live numbers; below them
the results of every scenario run so far.

## Scenarios

`src/game/animlab_script.h`: a spot to start from and steps (the stick, sprint / aim / fire, the view's yaw and pitch
swept through the step). Each begins with 1 s standing at its spot (not measured). A full push of the stick is a run
(4.0 m/s), `walk` pushes it 45 % (1.8 m/s), sprint 6.8, aiming caps any pace at 1.8 (`game/player.h`).

| name | what |
|---|---|
| walk, run, sprint | 6 s straight |
| start_stop | run 1.5 s / stand 1.5 s three times, then walk / stand twice |
| turn90 | run; the view turns 90 deg right in 0.25 s; back; 90 deg left |
| turn180 | run; turn about in 0.3 s; run back; turn about |
| strafe | left 3 s, right 3 s, left 3 s |
| backpedal | walk backwards 3 s, run backwards 3 s |
| aim_walk | aimed: forward, back, left, right, 2.5 s each |
| aim_sweep | aimed, standing at the firing spot: pitch -60 .. +60, then yaw -90 .. +90 |
| aim_sweep_walk | the same sweeps walking forward |
| shoot | aimed at the dummies: three bursts standing, three strafing |
| ramp10, ramp20 | run up, over and down the ramp, turn about, run back |
| stairs | run up and down the stairs, back, then walk over |

## The numbers

`src/anim/gait_metrics.h` - one definition, shared with the unit tests and meant for the offline harness too:

| column | meaning |
|---|---|
| speed_m_s | the body's mean speed over the ground |
| slide_cm_s | a PLANTED foot's mean speed over the ground: the clip's contact flag AND the foot within 3 cm of the lowest it has been over its ground (the `vibe_animbench slide` rule); `slide_worst_cm_s` the worst frame, `planted_pct` of foot-frames |
| hip_rms_cm, hip_p2p_cm | the hips' sideways offset in the body's own frame: its RMS about its mean, and peak to peak |
| switches_per_s | the motion matcher's jumps to another clip or frame (its `switches` counter) |
| flips_per_s | the mirrored flag changing |
| pop_cm, pop_joint | the largest change of a joint's velocity between two frames as a distance at 60 Hz (16 main joints, model space); smooth motion ~1 cm, a snap 5 - 20 cm |
| mbricks_pct | frames whose base pose MotionBricks gave (`mbricks_player::policy_now().model`) |
| aim_err_deg | while aimed: the angle at the muzzle between the barrel and the way to the crosshair's point (mean, worst) |
| last_clip | the clip playing at the end |

Each finished scenario appends a line to `<out>.csv` (`VIBE_ANIMLAB_OUT`, default `build/trshot/animlab`) and logs
`[animlab] result <name>: ...` with the same numbers.

Without the game (2026-12-12, agent "gait2"): `vibe_animgait motion <asset> lab_walk lab_strafe ...` runs the flat
scenarios of this script (not the ramps and stairs) through the same controller and animator offline, measured with these
same metrics (`src/anim/gait_meter.h` over `gait_metrics.h`) plus a joint-turn pop and the carrying knee - seconds for all
of them, so a change can be tried before the lab is started (docs/animation/lafan.md "Motion").

## Capture

`VIBE_ANIMLAB_CAPTURE=1` (or F8): 2 s into a scenario's steps (earlier for a short one) 12 frames over one second from a
fixed side camera, then 12 over the shoulder; each strip is `<out>_<scenario>_side.png` / `_shoulder.png` (6 x 2 frames at
a third of the size), the frames `<out>_<scenario>_<view>_NN.png`. The window's own size (run.sh: 1280 x 720). With
`tools/anim/animlab.sh` and ffmpeg on the PATH each sequence also becomes an mp4 and a gif (12 frames a second: real time).

## Hooks

`VIBE_ANIMLAB=1|all|<names>` (as `--animlab`), `VIBE_ANIMLAB_OUT=<prefix>`, `VIBE_ANIMLAB_CAPTURE=1`, `VIBE_ANIMLAB_AT=<x>,<y>,<z>`.
Tests: `[animlab]` in `vibe_anim_tests` (`tests/anim/test_animlab.cpp`: the metrics' maths, the script's sampling, the
floor's slopes and steps, every scenario's path stays on the floor).

## Start-up (measured 2026-12-12, RTX 4080 machine, warm caches, 1280 x 720, other agents building beside it)

Seconds since the process was created, from the `[boot]` lines (`VIBE_LOG_INIT=1` for the steps):

| | the game (same day) | lab, preset only | lab, + only the own jeep |
|---|---|---|---|
| device | 1.0 - 4.4 | 1.1 | 1.0 |
| world | +6 - 8 | +10.3 (cars 4.0 of it) | +5.3 |
| textures | +2.2 - 7.6 | +3.2 | +6.3 |
| start's shaders | +1.9 - 2.6 | +2.6 | +1.8 |
| **first frame** | **16.6 - 25.8** | **18.5** | **15.1** |

The lab is NOT yet under 10 s. What the 15 s is now: the world 5.3 s (terrain, roads, places' colliders and models, the
forest's placement - 0.3 s - and the castle's meshes), and `init_textures` 6.3 s, nearly all of it one wait in
`load_foliage_textures` (`[tex-step] up to line 655: 5880 ms`): the leaf atlas and the tree impostors' bake (2.1 s on a
worker) and the hand-made places' materials (office, rocket, station: decoded and their normal maps made on the CPU).
With the world shorter that chain is what the start waits for. **Next step for a start under 10 s**: in the lab, leave
the places' materials and the tree impostors out of `load_foliage_textures` (their slots keep the placeholder - the
places are kilometres away) and the place content functions of `init_world` (the launch site, the station, the outposts:
their meshes are never in view from the lab). Each needs a check that nothing reads what is not made.

## Baseline on main (d17a7e77, 2026-12-12)

`tools/anim/animlab.sh animlab_v2 all` (60 Hz fixed step, so a run gives the same numbers again):

| scenario | m/s | slide cm/s (worst) | planted % | hips rms / p2p cm | switches/s | flips/s | pop cm (joint) | MB % | aim deg (worst) |
|---|---|---|---|---|---|---|---|---|---|
| walk | 1.78 | 0.6 (3) | 20 | 0.54 / 3.1 | 2.34 | 2.01 | 7.6 (LeftFoot) | 0 | - |
| run | 3.95 | 0.8 (2) | 18 | 0.52 / 2.1 | 3.01 | 2.67 | 13.1 (LeftFoot) | 0 | - |
| sprint | 6.73 | 2.0 (83) | 13 | 1.01 / 3.4 | 3.68 | 1.00 | 17.6 (RightLeg) | 0 | - |
| start_stop | 1.58 | 3.0 (323) | 38 | 0.97 / 6.1 | 2.60 | 1.27 | 13.8 (LeftFoot) | 0 | - |
| turn90 | 3.67 | 1.0 (28) | 21 | 0.85 / 6.5 | 3.70 | 2.16 | 15.5 (RightFoot) | 0 | - |
| turn180 | 3.52 | 2.3 (197) | 23 | 1.40 / 8.1 | 3.69 | 2.24 | 18.0 (RightFoot) | 0 | - |
| strafe | 3.52 | **39.4 (992)** | 21 | **4.36 / 30.8** | 3.31 | 2.20 | 21.3 (LeftFoot) | 0 | - |
| backpedal | 2.51 | 1.2 (113) | 27 | 1.28 / 5.2 | 1.58 | 0.86 | 15.7 (LeftLeg) | 0 | - |
| aim_walk | 1.60 | 5.1 (461) | 36 | 0.95 / 6.5 | 2.55 | 0.73 | 9.9 (RightLeg) | 0 | 0.01 (0.02) |
| aim_sweep | 0.00 | 1.9 (140) | 91 | 0.26 / 1.5 | 0.62 | 0.00 | **35.4 (LeftForeArm)** | 0 | 0.17 (2.55) |
| aim_sweep_walk | 1.79 | 1.8 (24) | 43 | 1.10 / 5.4 | 1.85 | 0.77 | **34.8 (LeftHand)** | 0 | 0.17 (2.56) |
| shoot | 0.77 | 2.3 (453) | 65 | 0.56 / 4.3 | 1.82 | 0.76 | 12.1 (LeftLeg) | 0 | 0.02 (0.13) |
| ramp10 | 3.62 | 2.0 (29) | 6 | 0.72 / 6.2 | 2.93 | 2.74 | 15.8 (LeftLeg) | 0 | - |
| ramp20 | 3.64 | **12.2 (388)** | 12 | 1.18 / 11.1 | 3.02 | 2.55 | 19.9 (LeftLeg) | 3 | - |
| stairs | 2.62 | 2.7 (115) | 9 | 1.57 / 8.8 | 3.09 | 2.42 | 18.4 (LeftLeg) | 52 | - |

What stands out: strafing slides its planted feet (39 cm/s, single frames up to 10 m/s) and sways the hips 31 cm peak to
peak; the matcher jumps 2 - 4 times a second and flips the mirror about as often on straight paces; the aim sweeps pop
the support arm (35 cm at 60 Hz somewhere in the sweep); the 20 degree ramp slides 12 cm/s; the walk ends on a run clip
(`lafan_run2`) played at 1.8 m/s. Numbers, not verdicts: look at the strips and the mp4s before changing anything.
