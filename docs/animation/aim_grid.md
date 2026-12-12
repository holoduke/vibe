# The aim pose grid

(2026-12-12, agent "aimgrid"; the owner: "make the player's aiming and shooting pose read like a top third-person
shooter".) Nine authored poses of the upper body for a rifle at the shoulder, blended by the aim's pitch and yaw and put
on additively over whatever the legs do. Code: `src/anim/aim_grid.h`, `CharacterAnimator::upper_body`
(`character_animator.cpp`). Source of the poses: `tools/anim/aim_grid.py` (Blender). Checks: `tools/anim/aimgrid_main.cpp`
(`vibe_animaimgrid`), `tests/anim/test_aim_grid.cpp` (`[aimgrid]`).

## Why

Before it, an aim off the centre was spread over the body by fixed shares: all of the yaw on the three spine joints
(the chest turned the full 60 degrees on the hips - a statue on a turntable), 30 % of the pitch on the spine, 20 % on the
neck, 30 % on the head, and the collarbones as the locomotion had them. The shouldered pose in `arms()` then brought the
rifle to the eye and turned the right collarbone to the butt. At a steep aim the shares were wrong - the trunk hardly
leaned back aiming up or over aiming down, the shoulders did not go with the gun - and the fix-ups in `arms()` hit their
limits (the head turns at most 9 degrees onto the sight, the rifle slides at most 7 cm to the pocket).

## The poses

Pitch -60 / 0 / +60 degrees by yaw (from the hips) -60 / 0 / +60. Each pose is, for Spine, Spine1, Spine2, Neck, Head and
the two collarbones, the joint's turn in MODEL space from the centre pose; the centre is the identity. They are authored
by hand in `tools/anim/aim_grid.py` as an animator sets keys (a turn per bone in its parent's frame: yaw, pitch, side; the
collarbones forward / up) and evaluated in Blender on the player's own armature, built from the shipped skeleton. Nothing
comes from a capture (LaFAN1's licence forbids shipping a derivative; no MetaHuman or other third-party clip either).

The rules the poses follow:

- **Pitch.** The trunk leans back to aim up - a little at the lumbar joint, most at the chest: about 20 degrees at +60, inside
  a back's 30 - and folds over to aim down (about 22 at -60). Neck and head carry the rest so the face is on the stock,
  pitched some 10 degrees less than the line of sight (the cheek lies on the stock, the eye looks along it).
- **Yaw.** The trunk winds up from the waist (7 + 12 + 17 = 36 degrees at 60) and the neck and head take the rest (24).
- **Collarbones.** They go with the gun: aiming up both lift (the trigger side more: the butt rides up in the pocket);
  aiming down both come forward over the gun; aimed left the trigger shoulder comes forward and the support one back,
  aimed right the other way round (the support arm reaches across the body).
- **Corners.** Twist and lean a little less than their sum (a spine bent back twists less), and the trunk leans over
  toward the low side: up-right lifts the right shoulder, down-right drops it.
- **Arms are not in the grid.** The hands are fitted to the grips (`arms()`), the elbows go where the forearms line up
  with the hands (`arm_swivel.h`); the grid moves the shoulders they hang from.

To change a pose: edit `POSES` (the functions `edge_pitch`, `edge_yaw`, `corner`) in `tools/anim/aim_grid.py`, then

```bash
build_<name>/vibe_animaimgrid.exe skeleton assets/character/soldier.qanim $TEMP/player_skeleton.json
"/c/Program Files/Blender Foundation/Blender 5.3/blender.exe" -b --factory-startup --python tools/anim/aim_grid.py -- \
    $TEMP/player_skeleton.json src/anim/aim_grid_data.inc [$TEMP/aim_grid.blend]
build_<name>/vibe_animaimgrid.exe check assets/character/soldier.qanim build/trshot/aimgrid      # numbers + pictures
```

(the `.blend` holds the nine poses as frames 1 - 9, row by row from pitch -60, to look at or to key by hand - a pose keyed
there is not read back; the table in the script is the source).

## At run time

`CharacterAnimator::upper_body`, seen from outside with a rifle shouldered and aimed (`in.sight_aim`, not the own view):

1. weight `g` = `AnimTuning::aim_grid` (1) x the aim's own eased weight (`aim_w_`: up in about 0.2 s, down in 0.4) x drawn
   x not reloading x not stowed x not carried x alive x the weapon's `stock` (a pistol: 0 - there is no grid for a pistol
   held out in two hands; the player has no pistol);
2. the aim clamped to the grid (+-60) is looked up - bilinear over the four cells around it, per joint a normalised
   weighted sum of the turns (all within one hemisphere of the identity), taken `g` of the way from the identity - and put
   on joint by joint, parents first, each turned about the model's axes by what it adds to its parent (`aimgrid::increment`);
3. the procedural spread is left what the grid did not take: `aim - g x covered aim` - all of it at the ready, in the own
   view and with `aim_grid=0`; the part beyond +-60 degrees (the aim goes to -70 / +80 and the twist to the turn in place
   at 65) with the grid on;
4. then, as before: recoil on the chest, the head to the stock when not shouldered, the life layers, the hit flinch, and in
   `arms()` the shouldered fix-up (chest forward a little, the head onto the sight, the collarbone to the butt, the rifle
   into the pocket, the eye onto the line of sight) and the rifle turned about its butt until the bore goes through the
   aim point. Nothing procedural was removed: every part of it is still what the ready, the own view and the aim beyond
   the grid use, and the fix-ups are what puts the eye and the barrel exactly on the line.

`VIBE_ANIM_TUNE=aim_grid=0` switches the grid off; `CharacterAnimator::aim_grid_weight()` says how much is on.
A per-shot additive kick was not added: the shot already kicks the gun, the chest and (through the kicked butt) the
right collarbone, and it could not be judged without a game run.

## Measured

`vibe_animaimgrid check` on the shipped `soldier.qanim` (standing, the third-person weapon style, the aim point 30 m out;
without the LaFAN1 cook, so no captured aim under it). Trunk = Spine2 against the hips, head = Head against Spine2
(degrees; + up / + right); the player's stance leans the chest 20 degrees forward at the centre. Collarbone = the right
one's lift from rest in the chest's frame (arms() turns it to the butt).

| aim (pitch, yaw) | grid | trunk pitch / yaw | head on chest pitch / yaw | R collarbone lift | barrel off aim | butt to pocket | eye off sight line |
|---|---|---|---|---:|---:|---:|---:|
| 0, 0 | off / on | -20 / 0 | -16 / +4 | 33 | 0.18 deg | 2.0 cm | 3.3 cm |
| +60, 0 | off | -2 / 0 | +11 / +7 | 28 | 0.13 | 1.2 | 1.1 |
| +60, 0 | on | +12 / 0 | +2 / +2 | 25 | 0.17 | 0.1 | 2.3 |
| -60, 0 | off | -38 / 0 | -45 / +13 | 51 | 0.13 | 0.3 | 0.2 |
| -60, 0 | on | -52 / +1 | -37 / +8 | 44 | 0.16 | 1.8 | 1.0 |
| 0, +60 | off | -16 / +62 | -16 / +4 | 33 | 0.18 | 2.0 | 3.2 |
| 0, +60 | on | -18 / +41 | -17 / +22 | 30 | 0.19 | 2.0 | 3.9 |
| 0, -60 | off | -16 / -62 | -16 / +4 | 33 | 0.18 | 2.0 | 3.3 |
| 0, -60 | on | -18 / -41 | -16 / -15 | 32 | 0.17 | 1.7 | 2.3 |
| +60, +60 | on | +14 / +38 | +7 / +19 | 28 | 0.12 | 0.3 | 0.3 |
| -60, -60 | on | -49 / -41 | -42 / -11 | 51 | 0.13 | 0.0 | 0.0 |

What changes: the chest no longer turns the whole aim's yaw on the hips (62 -> 41 degrees; the head takes the rest), the
trunk leans back 14 degrees more aiming up and folds 14 more aiming down, and with that the trigger collarbone has to be
lifted less aiming down (51 -> 44 degrees). The barrel stays on the aim point (under 0.2 degrees everywhere: the last step
of arms() does it), the butt in the pocket (2 cm at most) and the eye within 4 cm of the line of sight (3.3 at the centre,
with or without the grid). The run-time joint limits change nothing on the trunk, neck and head (test below); the
wrists are another matter - see "Open".

Pictures (the same aim without the grid in light grey under each figure): `build/trshot/aimgrid_side.png`,
`aimgrid_front.png`, `aimgrid_over.png` (rows pitch +60, 0, -60; columns yaw -60, 0, +60), `aimgrid_before_*.png`
(without the grid), `aimgrid_between.png` (30/30, -30/-45, 45/-20, -45/50, and beyond the grid 75/0, -68/20; side, front,
over the shoulder).
The lab's strips: `build/trshot/aimgrid_lab_<scenario>_{side,shoulder}.png` / `.gif` (with the grid), `aimgrid_lab_before_<scenario>_*.gif`
(without).

In the animation lab (`tools/anim/animlab.sh <shot> aim_sweep,aim_sweep_walk,aim_walk,shoot BUILD=<build>`, the same exe
with `VIBE_ANIM_TUNE=aim_grid=0` for "off"):

| scenario | pose pop off -> on | barrel to crosshair, mean / worst (deg) off -> on |
|---|---|---|
| aim_sweep | 36.1 (LeftHand) -> 36.2 (LeftHand) | 0.16 / 2.42 -> 0.17 / 2.55 |
| aim_sweep_walk | 35.2 (LeftForeArm) -> 35.8 (LeftForeArm) | 0.17 / 2.72 -> 0.18 / 2.88 |
| aim_walk | 9.9 (RightLeg) -> 9.9 | 0.02 / 0.02 -> same |
| shoot | 12.1 (LeftLeg) -> 12.1 | 0.02 / 0.13 -> same |

The sweeps' 35 cm pop is there with or without the grid. Offline (`vibe_animaimgrid sweep`, the same sweep) it is the
script's own start: the view is put from 0 to -60 degrees of pitch in one frame - 43 cm on the support hand without the
grid, 48 with it; through tps.cpp's 0.035 s aim spring 7 cm, and every other frame of the sweep under 4 cm either way.

## Open

- **Wrists at a steep aim up.** The run-time joint limits take up to 75 - 80 degrees off a wrist aiming 60 up (42 at
  the centre), with or without the grid: the hands are fitted to the grips by arms() and the clamp in
  `player_body.cpp body_push_pose` fixes it last. A matter of the hands' grip rules, not of the grid.
- **The trigger collarbone** is still lifted 33 degrees at the centre and 44 - 54 aiming down by arms()'s shouldered
  fix-up (it turns the collarbone to the butt, up to 0.9 rad). The grid reduces it aiming down; a lower centre needs the
  rifle's pocket and eye-relief numbers looked at.
- Checked offline only (stick figures, numbers): not yet looked at in the game, on the mesh, while moving or in
  multiplayer (the other players' copies take it too: they aim with `sight_aim`).
- No pistol grid (the player has no pistol; an officer's pistol, `stock` 0, gets the procedural spread as before).

## Tests (`[aimgrid]`, vibe_anim_tests)

- the blend weights are continuous, never negative, sum to one; the sampled pose is continuous over sweeps of pitch and
  yaw, the identity at the centre and at weight 0, and holds its edge beyond the grid;
- the poses aim where they say (the face within 12 degrees of the aim) with the trunk taking a real
  share, but not all of it;
- joint limits (`joint_limits.h`): the head on the chest inside the cook's ranges in every pose and blend; on the real
  asset, aimed across the grid, the run-time clamp would change the trunk, neck and head by less than a degree;
- real asset: across the grid the barrel is within half a degree of the aim point, the butt within 6 cm of the pocket, the
  eye within 2 cm of the line of sight, and none of them worse than without the grid;
- real asset: the grid comes and goes with the aim without a pop (no trunk, neck or collar joint turns more than 6 degrees
  in a frame; the weight moves less than 0.35 a frame).
