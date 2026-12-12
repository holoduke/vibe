# The `VIBE_*` environment hooks

Written by `perl tools/dev/hooks.pl` from the code - do not edit by hand. A hook is an environment variable the game
reads (tests, measurements, opt-outs): `VIBE_X=1 build/vibe.exe`, or `VAR=val` among the extras of `tools/dev/run.sh`.
"What the code says" is the comment on the line that reads the hook; an empty cell means nobody wrote one - open the
file. The dated rounds in `docs/ARCHITECTURE.md` tell the story behind most of them (search the name there).
`tests/test_hooks.cpp` fails while this table and the code name different hooks.

1224 hooks.

| Hook | Read in (`src/`) | What the code says | Told in `ARCHITECTURE.md` under |
|---|---|---|---|
| `VIBE_AA_HUNT` | `engine/vk_engine/vehicles/air_combat.cpp` | VIBE_AA_HUNT=1: every players' aircraft in the air is the AA's target | The flown aircraft's systems, weapons and the AA's fire at it (2026-12-04) |
| `VIBE_ADS` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_AIM_FOV` | `engine/vk_engine/render/world_render.cpp` |  |  |
| `VIBE_AIRFIELD_JET_LAND` | `engine/vk_engine/places/airfield.cpp` |  | The airfield: a military airbase in the green valley north of the river (2026-11-27) |
| `VIBE_AIRFIELD_JET_SOON` | `engine/vk_engine/places/airfield.cpp` |  | The airfield: a military airbase in the green valley north of the river (2026-11-27) |
| `VIBE_AIRFIELD_LIGHTS_TOWER` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/signals.cpp` | 2026-12-07, the third round: split phases - signals.cpp; VIBE_AIRFIELD_LIGHTS_TOWER=1: the tower's two, the left turn in giving way to the southbound lane | The airfield's mouth, third round: the staff lane, a quicker way out (2026-12-07, agent "gate") |
| `VIBE_AIRFIELD_ROLLOUT` | `engine/vk_engine/places/airfield.cpp` |  | The aircraft: exhaust and afterburner, wheels and struts, shadows (2026-11-27, night) |
| `VIBE_AIRFIELD_RUNUP` | `engine/vk_engine/places/airfield.cpp` | VIBE_AIRFIELD_RUNUP=1: an engine run-up on the brakes, held | The aircraft: exhaust and afterburner, wheels and struts, shadows (2026-11-27, night) |
| `VIBE_AIRFIELD_SEARCH` | `engine/vk_engine/places/world.cpp` | where the airfield could go: vk_engine/airfield.cpp | The airfield: a military airbase in the green valley north of the river (2026-11-27) |
| `VIBE_AIRFIELD_SHOT_ROLLOUT` | `engine/vk_engine/places/airfield.cpp` |  | The airfield: a military airbase in the green valley north of the river (2026-11-27) |
| `VIBE_AIR_BAKE` | `engine/vk_engine/terrain/terrain_bake.cpp` | VIBE_AIR_BAKE=0: not from the air, as before | The terrain in passes: hit, ground, water (2026-11-27) |
| `VIBE_AIR_CHASE` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/vehicles/spacejets.cpp` | VIBE_TEST_RACE=run/quick/results/wreck/armed: a race at the dirt track run by hooks (places/race_game.cpp); the camera's hold is off with it (and off with VI... | Air traffic: a plane once in a while (2026-12-08) |
| `VIBE_AIR_SEED` | `engine/vk_engine/vehicles/spacejets.cpp` | VIBE_AIR_SEED=<n>: the air traffic's schedule from this seed (alone; a session always uses the shared one) | Air traffic: a plane once in a while (2026-12-08) |
| `VIBE_AIR_SOON` | `engine/vk_engine/vehicles/spacejets.cpp` | VIBE_AIR_SOON=<n>: a patrol of n aircraft (1..4) at once, 5 s in (a test of the routes and the formation) | Air traffic: a plane once in a while (2026-12-08) |
| `VIBE_ANIMLAB` | `engine/vk_engine/player/animlab.cpp`, `main.cpp`, `engine/vk_engine/core/settings.cpp` | VIBE_ANIMLAB=1 / all / <scenario>,...: start in the animation lab (as --animlab); with names: run those scenarios one after the other, then end a timed run | `src/engine/vk_engine/` by topic |
| `VIBE_ANIMLAB_AT` | `engine/vk_engine/player/animlab.cpp` | VIBE_ANIMLAB_AT=<x>,<y>,<z>: the lab's floor (its top middle) there instead |  |
| `VIBE_ANIMLAB_CAPTURE` | `engine/vk_engine/player/animlab.cpp` | VIBE_ANIMLAB_CAPTURE=1: each scenario also writes two strips of 12 frames over a second, from the side and over the shoulder (and the frames themselves) | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_ANIMLAB_OUT` | `engine/vk_engine/player/animlab.cpp` | VIBE_ANIMLAB_OUT=<path prefix>: where the lab writes <prefix>.csv and its strips <prefix>_<scenario>_<view>.png (build/trshot/animlab) |  |
| `VIBE_ANIM_ASSET` | `engine/vk_engine/player_body.cpp` | VIBE_ANIM_ASSET=<path.qanim>: this cooked set instead of soldier.qanim (a test cook with extra clips beside the game's own) | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_ANIM_DEBUG` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_ANIM_LOD` | `engine/vk_engine/net/multiplayer.cpp` |  |  |
| `VIBE_ANIM_LOG` | `engine/vk_engine/net/multiplayer.cpp` | read once: this runs every frame |  |
| `VIBE_ANIM_SERIAL` | `engine/vk_engine/player_body.cpp` | A/B: one after the other | Loading and hiccups while moving, 2026-12-10 (agent "hitch") |
| `VIBE_ANIM_TUNE` | `engine/vk_engine/player_body.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_ASYNC_NO_BATCH` | `engine/mesh.cpp` | VIBE_ASYNC_NO_BATCH=1: one submit per upload / build, as before | Frame time round, 2026-12-08 (agent "fps1"): where a frame goes per scene, the trees, two kinds of hitch |
| `VIBE_AUDIO_RECORD` | `engine/audio.cpp` | VIBE_AUDIO_RECORD=<file.wav>: the game's whole mix is written to that file too (a video's soundtrack) | The driven car's voice: cabin, shifts, limiter, pops, start and stop, the road, the echo (2026-12-12, agent "carsnd") |
| `VIBE_BAKE_FLY_RATE` | `engine/vk_engine/terrain/terrain_bake.cpp` | VIBE_BAKE_FLY_RATE=<texels a second>: what the baked ground's strips may cost in the air (0: every level kept, as before 2026-12-11) | Defects of the picture tour, second half (2026-12-10, agent "tourB") |
| `VIBE_BAKE_K_STEPS` | `engine/vk_engine/terrain/terrain_bake.cpp` | VIBE_BAKE_K_STEPS=1: the camera's height factor in the hash in 11 steps, every step all ten levels made again (before 2026-12-07) | 4. Frame time |
| `VIBE_BAR_COUNTER_BOARD` | `engine/vk_engine/npc_world.cpp` | VIBE_BAR_COUNTER_BOARD=1: the bar keeper's counter is a 6 cm board for the limb guard, as before 2026-12-10 (to compare) | Leftovers: the bartender's brows and smile, long sleeves, out of a high cab, a talker's elbow, the keeper's wrists (2026-12-10, agent "left") |
| `VIBE_BENCH_PLACES` | `engine/place_index.h` | VIBE_BENCH_PLACES=<n>[,<km>]: n made-up place packages scattered over a square of <km> km (60) round home - index records, slots and ground shapes without mo... | Step 2: nothing far away costs at start-up; packages are found by coordinates |
| `VIBE_BLAS_PER_PART` | `engine/vk_engine/places/castle_mesh.cpp` | VIBE_BLAS_PER_PART=1: one submit per part, as before (to compare). | Frame time round, 2026-12-08 (agent "fps1"): where a frame goes per scene, the trees, two kinds of hitch |
| `VIBE_BLOOD_FLUID` | `engine/vk_engine/render/blood_fluid_gpu.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_BODY_AIR` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_BACK` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_BACK_DOWN` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_BACK_FP` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_BACK_FP=<m>: in first person, looking level, the eye this far in front of the body (0.04; 0.11 as before 2026-12-10) | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_BODY_CARRY` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_CARRY=1 (with VIBE_BODY_FRONT): the rifle carried low, as somebody else running with it is seen (net_anim.h) | Weapons, deaths, aircraft, the rocket on the network (2026-11-27) |
| `VIBE_BODY_CLIP` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_CLIP="<clip>,...": the body in front shows each action clip as cooked, POSES moments each (picture strips) | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_BODY_CLIP_FROM` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_CLIP_HOLD=<frames> each moment is held (30), VIBE_BODY_CLIP_FROM=<frame> the first begins |  |
| `VIBE_BODY_CLIP_HOLD` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_CLIP_HOLD=<frames> each moment is held (30), VIBE_BODY_CLIP_FROM=<frame> the first begins |  |
| `VIBE_BODY_CLIP_POSES` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_CLIP_POSES=<n>: moments shown per clip (6) |  |
| `VIBE_BODY_CROWD` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_DEBUG` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_FIRE` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_FRONT` | `engine/vk_engine/player_body.cpp` | looked at from outside by the test hook or in third person: as others see it | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_BODY_RELOAD` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_REST` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_RT_INSET` | `engine/vk_engine/render/body_rt.cpp` |  |  |
| `VIBE_BODY_RT_ONE` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_RT_ONE=1: everybody's ray-traced copy is the soldier in his kit, as before 2026-12-06 (to compare) | People: the plate at the neck, flickering skin, lying down (2026-12-06, night) |
| `VIBE_BODY_RT_TEST` | `engine/vk_engine/render/body_rt.cpp` | Test hook: VIBE_BODY_RT_TEST=<n> adds n copies of the nearest soldier, a metre apart (the cost of n more). |  |
| `VIBE_BODY_STRAFE` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_BODY_TURN` | `engine/vk_engine/player_body.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_BODY_WALK` | `engine/vk_engine/player_body.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_BODY_WALKBACK` | `engine/vk_engine/player_body.cpp` | VIBE_BODY_WALKBACK=<m/s>: backward at that speed |  |
| `VIBE_BOX_RAIN` | `engine/vk_engine/core/game_loop.cpp` | VIBE_BOX_RAIN=1 brings it back.) | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_CACHE_DIR` | `engine/cache_dir.h` |  | Start-up: the timeline and what was done about it (2026-12-04) |
| `VIBE_CANOPY_LAMP` | `engine/vk_engine/core/descriptors.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_CARS_UNSHARED` | `engine/vk_engine/jeep.cpp` | VIBE_CARS_UNSHARED=1: every players' car its own meshes, as before 2026-12-07 (a second car of a model shares the first one's) | 4. Frame time |
| `VIBE_CAR_ABS` | `engine/cage_car.cpp` |  | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_CAR_BEAM_DAY` | `engine/vk_engine/jeep.cpp` | dusk it comes up to full. VIBE_CAR_BEAM_DAY=1: as before (full strength by day too). | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_CAR_CAGE` | `engine/vk_engine/jeep.cpp` |  | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_CAR_CAM_LOW` | `engine/vk_engine/jeep.cpp` | VIBE_CAR_CAM_LOW=1: as it was.) | World sound and live engines (2026-11-30) |
| `VIBE_CAR_CAM_OLD` | `engine/vk_engine/jeep.cpp` | tests: the chase view as before 2026-11-27 - no easing in a roll, the origin as pivot | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_CAR_CORE` | `engine/cage_car.cpp` | VIBE_CAR_CORE=0: no hidden core mass in the driven car (all on the shell, as before 2026-12-04) | The car in a hit: crush, kerbs, walls (2026-12-04) |
| `VIBE_CAR_CRUSH` | `engine/cage_car.cpp` |  | The car in a hit: crush, kerbs, walls (2026-12-04) |
| `VIBE_CAR_FOV_BOOST` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_CAR_FOV_SPEED` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_CAR_LANDING` | `engine/car_landing.h` | 0: the landing rule off - every body contact a blow at its speed, the speed lost a crash, the arms bent from 7 m/s | Landings: what a jump costs (2026-12-05) |
| `VIBE_CAR_OFFROAD` | `engine/vk_engine/jeep.cpp` |  | Cars: off-road springs, grip by the ground; damage - scratches, pieces that come off, dents (2026-11-27) |
| `VIBE_CAR_PIVOT` | `engine/cage_car.cpp` | VIBE_CAR_PIVOT=0: a kerb stops the wheel's foot sideways only (the car turned about its middle and hopped, as before 2026-12-04 round 3) | The car in a hit: crush, kerbs, walls (2026-12-04) |
| `VIBE_CAR_SHOVE` | `engine/cage_car.cpp` |  | The car in a hit: crush, kerbs, walls (2026-12-04) |
| `VIBE_CAR_SOUND_GAIN` | `engine/vk_engine/jeep.cpp` |  | Car sound (2026-11-25) |
| `VIBE_CAR_STAB` | `engine/tyre_brush.cpp` |  | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_CAR_TRIP` | `engine/cage_car.cpp` |  | The car in a hit: crush, kerbs, walls (2026-12-04) |
| `VIBE_CAR_TUNE` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_JEEP_PERF (docs/ARCHITECTURE.md "Handling, 2026-11-27"). VIBE_CAR_TUNE=old: as before. | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_CFG` | `engine/vk_engine/internal.h` | VIBE_CFG=<path>: another settings file (test runs use a copy, so a game the user is playing is not disturbed). | The terrain's temporal upscaler (2026-11-24) |
| `VIBE_CHECK_TLAS` | `engine/vk_engine/core/helpers.cpp` |  | Working on it |
| `VIBE_CIRRUS` | `engine/vk_engine/render/atmosphere.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_CLIFF_SLOPE` | `engine/vk_engine/nature/rock_cliffs.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_CLOUD_RES` | `engine/vk_engine/render/atmosphere.cpp` |  | The optimisation round: what the reference game does and what we do |
| `VIBE_CLUTTER_NO_STILL` | `engine/vk_engine/render/clutter_shadow.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_COCKPIT_EYE` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_COCKPIT_LEVEL` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_COMMUTERS` | `engine/vk_engine/npc_world.cpp` | 250 since 2026-12-10: a quarter of them drive to the shopping centre; 220 before | The commuters: cars that drive to the tower, park, and go in (2026-12-01) |
| `VIBE_COOK_CONTACT_TRACE` | `anim/offline/raw_clip.cpp` | diagnosis: what the rule saw in this foot | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_CROWD_CAM` | `engine/vk_engine/npc_world.cpp` | VIBE_CROWD_CAM | The crowd: running from shots, hiding, gathering round a body (2026-12-01) |
| `VIBE_DEBRIS_OLD` | `engine/vk_engine/nature/plant_gpu.cpp` |  | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_DEBUG_MBRICKS` | `anim/mbricks_planner.cpp` | VIBE_DEBUG_MBRICKS=1: every call of the player's MotionBricks planner on stderr (wish, the target window picked) |  |
| `VIBE_DEBUG_REFL_CAUSTICS` | `engine/vk_engine/water/water_sim.cpp` |  | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_DEBUG_SOLVER` | `engine/vk_engine/water/water_solver.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_DEBUG_STREAM_EDGE` | `engine/vk_engine/water/water_wet.cpp` | terrain_raymarch.frag: the ground beside the stream painted by the rule that left it dry | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_DEBUG_SURF` | `engine/vk_engine/water/water_wet.cpp` |  | Water after the reference game: wind, swell, surf, caustics, the river's current (2026-11-26) |
| `VIBE_DEBUG_WATER_OVER` | `engine/vk_engine/water/water_sim.cpp` | VIBE_DEBUG_WATER_OVER=1: y 3 - the deferred pass paints where it laid the water over an object, magenta | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_DLSS_FG` | `engine/vk_engine/render/dlss.cpp` | test override | Working on it |
| `VIBE_DLSS_RR_PRESET` | `engine/vk_engine/render/dlss.cpp` |  | Graphics quality rows (2026-11-23) |
| `VIBE_DOF_DEBUG` | `engine/vk_engine/render/post_fx.cpp` | VIBE_DOF_DEBUG=1: the depth of field's circles as colours (dof_comb.comp) | Story and cutscenes (2026-12-10, agent "intro") |
| `VIBE_DUMP_DEFAULTS` | `engine/vk_engine/core/settings.cpp` | VIBE_DUMP_DEFAULTS=<file>: writes what a new installation starts with (the code's defaults, before any settings file is read) | "I want to change ..." -> open this |
| `VIBE_DUMP_DELTA` | `engine/vk_engine/terrain/terrain_textures.cpp` | VIBE_DUMP_DELTA=<x>,<z>: the land's height above its baseline round that place, 3 m apart (cm), to the log. | Grass mask: the slope is never the saved one (2026-11-25) |
| `VIBE_DUMP_GRASS` | `engine/vk_engine/terrain/terrain_textures.cpp` | VIBE_DUMP_GRASS=<x>,<z>: the grass mask's presence round that place, 3 m apart (0..255), to the log. | Grass mask: the slope is never the saved one (2026-11-25) |
| `VIBE_DUMP_HEIGHTS` | `engine/vk_engine/game_loop_test.cpp` |  | Leaving the planet (state: 2026-11-18) |
| `VIBE_DUMP_IMPOSTORS` | `engine/vk_engine/places/world_textures.cpp` | test hook: the colour atlas as a raw RGBA file |  |
| `VIBE_DUMP_LEVEL` | `engine/vk_engine/net/net_audit.cpp` |  | Round 2 (2026-12-03, protocols 27 to 29): seen with two instances, more in the server module, the level in a file |
| `VIBE_DUMP_MAP` | `engine/vk_engine/places/power_lines.cpp`, `engine/vk_engine/places/world.cpp` |  | The castle lane: one lane of asphalt along the river, its bridge, rocks and car park (2026-11-25) |
| `VIBE_DUMP_PLAN` | `npc/commute.cpp` |  | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_DUSK_SKY` | `engine/vk_engine/render/environment.cpp` | 2 - 5 degrees under, gone at 9 (where the night's own sky takes over). VIBE_DUSK_SKY=<x>. | World sound and live engines (2026-11-30) |
| `VIBE_DUST_SPRITES` | `engine/vk_engine/car_smoke.cpp` | VIBE_DUST_SPRITES=1: every wheel's dust as GPU particles (the way before 2026-12-04), not into the volume | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_DYING` | `engine/vk_engine/net/multiplayer.cpp` |  |  |
| `VIBE_EDITOR` | `engine/vk_engine/settings_types.h` | VIBE_EDITOR=1: the world editor (E, "Terrain Edit" tab) for a developer | `src/engine/vk_engine/` by topic |
| `VIBE_FACE_CAM` | `engine/vk_engine/npc_world.cpp` | VIBE_FACE_CAM=<m>[,<deg>[,<up>]]: with VIBE_NPC_CAM, the eye face-on before that person's face, no collision | People who look like people; what people carry (2026-11-27) |
| `VIBE_FACE_CAM_TURN` | `engine/vk_engine/npc_world.cpp` | VIBE_FACE_CAM_TURN=<deg>,<frames>[,<from frame>]: the face cam steps that far round the head every <frames> frames (one run, every side: the hair sheets) | MetaHuman people, stage 3d: hair in several groups, the bartender "nadia" (2026-12-08, agent "mh7") |
| `VIBE_FACE_CURVE` | `engine/vk_engine/people/face_morph.cpp` | VIBE_FACE_CURVE=<file.face>[,<from frame>]: the nearest shaped face plays a recorded line's face curve (assets/voice/...), round and round, 0.5 s apart, from... | MetaHuman people, stage 4: faces that talk, blink and emote (2026-12-08, agent "mh4f") |
| `VIBE_FACE_TALK` | `engine/vk_engine/people/face_morph.cpp` | VIBE_FACE_TALK=1 / "<viseme>:<s> ...": the nearest shaped face speaks a line of visemes, round and round (people/face_morph.cpp) | People who look like people; what people carry (2026-11-27) |
| `VIBE_FACE_TEST` | `engine/vk_engine/people/face_morph.cpp` | VIBE_FACE_TEST=<face unit/viseme/pose>[:<w>][+...] / cycle[:<frames>] / seq:<frames>:<a>,<b>,...: the nearest shaped face held in that shape (people/face_mor... | People who look like people; what people carry (2026-11-27) |
| `VIBE_FEET_AT` | `engine/vk_engine/game_loop_test.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_FEET_PADS` | `engine/vk_engine/game_loop_test.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_FIELD_LIM_VIEW` | `engine/vk_engine/core/descriptors.cpp` | VIBE_FIELD_LIM_VIEW=1: the meadow's limit for the ground by the frame's field of view, as before 2026-12-07 (to compare: the baked ground is then made again ... | Levels of detail, grouping, streaming and the woods' culling: measured, one cause fixed (2026-12-07) |
| `VIBE_FIRE_SPRITES` | `engine/vk_engine/car_smoke.cpp` | VIBE_FIRE_SPRITES=1: a burning car's flames as sprites again (car_crashfx.cpp), not burning gas in the smoke volume (before 2026-12-07) | Crash spectacle: wheels off, glass, sparks, engine fires (2026-12-05) |
| `VIBE_FOAM_SPLAT` | `engine/vk_engine/water/water_solver.cpp` | VIBE_FOAM_SPLAT=<k>: the cover one particle a cell gives, 1 - e^(-k N) (default 0.15; 0 = off) | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_FOG_LIGHTS` | `engine/vk_engine/render/atmosphere.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_FOG_LIGHTS_NO_SHADOW` | `engine/vk_engine/render/atmosphere.cpp` | test: the lights in the air without their shadow rays | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_FOG_NO_CLOUD_SHADOW` | `engine/vk_engine/render/atmosphere.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_FOG_NO_HISTORY` | `engine/vk_engine/render/atmosphere.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_FOG_PLAIN_UPSAMPLE` | `engine/vk_engine/render/lens_fx.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_FORCE_VENDOR` | `engine/vk_engine/core/setup.cpp` |  |  |
| `VIBE_FP_CUFF` | `engine/vk_engine/player_body.cpp` | VIBE_FP_CUFF=<m>: in first person the own forearms are made no thicker than this near the wrist (0: as made - the default since 2026-12-10; 0.028 as before) | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_FRAME_NORMAL_PRIORITY` | `engine/vk_engine.cpp` | VIBE_FRAME_NORMAL_PRIORITY=1: the frame thread at normal priority, as before 2026-12-10 (to compare) | Frame hitches on a busy machine: `tlas`, `+physics`, the traced trees (2026-12-10, agent "hitch", second part) |
| `VIBE_FSR3_NO_PREPARE` | `engine/vk_engine/render/frame.cpp` | dispatch_fsr3_fg_prepare; VIBE_FSR3_NO_PREPARE=1 leaves it out, as it was) |  |
| `VIBE_FSR_OLD_MOTION` | `engine/vk_engine/render/fsr3.cpp` | VIBE_FSR_OLD_MOTION=1: the scale as it was before 2026-12-06 (positive: the history looked up on the wrong side), to compare. | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_FULL_SHUTDOWN` | `engine/vk_engine.cpp` | leave now. (VIBE_FULL_SHUTDOWN=1 runs the complete teardown, for leak checks.) |  |
| `VIBE_GAIT_TRACE` | `anim/gait_harness.cpp` | VIBE_GAIT_TRACE=<scenario/*>: every frame of the harness's run on stdout | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_GI_BLOCK` | `engine/vk_engine/render/light_port.cpp` | bits 6-7: the block's side, 8 << n pixels; VIBE_GI_BLOCK=<0..3> | The bounce-light cache: who traces, and why (2026-12-03, third look) |
| `VIBE_GI_DEBUG` | `engine/vk_engine/render/light_port.cpp` |  | The bounce-light cache: who traces, and why (2026-12-03, third look) |
| `VIBE_GI_FEED` | `engine/vk_engine/render/light_port.cpp` | bits 24..30: the feeding period; VIBE_GI_FEED=<n>. Odd: no common factor with the 32 frames of the ray directions | The bounce-light cache: who traces, and why (2026-12-03, third look) |
| `VIBE_GI_OPT` | `engine/vk_engine/render/light_port.cpp` |  | The bounce-light cache: who traces, and why (2026-12-03, third look) |
| `VIBE_GLASS_INDOOR` | `engine/vk_engine/fx.cpp` |  | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_GLASS_PREP_OLD` | `engine/vk_engine/render/glass.cpp` | the old way: looked at on the main thread, 90 m out | The drive's hitches (2026-12-03) |
| `VIBE_GRASS_FAR` | `engine/veg_lod.h` | VIBE_GRASS_FAR=<m>: the far turf to that range instead of the grass distance setting (0: none, as before 2026-12-05) | Levels of detail and shader builds |
| `VIBE_GRASS_MIN_PX` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_GRASS_OLD_PICK` | `engine/veg_lod.h` | VIBE_GRASS_OLD_PICK=1: the GPU grass placed and picked as before 2026-12-05 (the rows; A/B in one build) | Levels of detail and shader builds |
| `VIBE_GRASS_OLD_TURF` | `engine/veg_lod.h` | VIBE_GRASS_OLD_TURF=1: the turf's distance scheme as before 2026-12-05 (A/B in one build) | Levels of detail and shader builds |
| `VIBE_GRASS_POP` | `engine/veg_lod.h` | VIBE_GRASS_POP=1: GPU grass pops at the size cut / thinning as before 2026-12-05 (no fade) | Levels of detail and shader builds |
| `VIBE_GRASS_SHADOW` | `engine/vk_engine/render/clutter_shadow.cpp` | VIBE_NO_GRASS_SHADOW=1: none; VIBE_GRASS_SHADOW=1: the long tufts only, 2: the near map only. | Levels of detail and shader builds |
| `VIBE_GRASS_SPRITES` | `engine/vk_engine/render/world_render.cpp` |  |  |
| `VIBE_GROUND_SUN_CACHE` | `engine/vk_engine/render/ground_sun.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_GROUND_SUN_DEG` | `engine/vk_engine/render/ground_sun.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_GROUND_VT_RAW` | `engine/vk_engine/terrain/terrain_bake.cpp` |  | Levels of detail and shader builds |
| `VIBE_GUARD_NO_WATCH` | `engine/vk_engine/npc_world.cpp` | VIBE_GUARD_NO_WATCH=1: guards keep their post's way when the player comes near (side views of the low ready) |  |
| `VIBE_HANG_DUMP` | `engine/crash_handler.cpp` | VIBE_HANG_DUMP=<s>: a run still going after <s> seconds logs every thread's stack and ends | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_HIZ_OLD` | `engine/vk_engine/nature/vegetation.cpp`, `engine/vk_engine/terrain/terrain_patches.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_HOT` | `engine/shader_hot.cpp` |  | Build speed (2026-12-03, second round) |
| `VIBE_HOUSE_PATH_LIFT` | `engine/vk_engine/places/rocket.cpp` | VIBE_HOUSE_PATH_LIFT=<m>: all of it that much higher - a test aid, to see it from afar | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_HW_SYNC` | `engine/vk_engine/places/highway_furniture.cpp` | VIBE_HW_SYNC=1: chunks made on the frame thread as before (A/B of the stall) | Video memory and RAM, and loading stalls (2026-12-05) |
| `VIBE_INDOOR_LAMP` | `engine/vk_engine/core/descriptors.cpp` |  |  |
| `VIBE_JAM_AT` | `engine/vk_engine/people/vehicle_space_world.cpp` |  | Traffic lights at the airfield's mouth (item 20) |
| `VIBE_JAM_CAM` | `engine/vk_engine/people/vehicle_space_world.cpp` |  | The jam ladder: nobody waits for ever at a hole (2026-12-05) |
| `VIBE_JET_RECORDED` | `engine/vk_engine/vehicles/spacejets.cpp`, `engine/vk_engine/vehicles/pilot.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_JOBS_NORMAL_PRIORITY` | `engine/jobs.cpp` | VIBE_JOBS_NORMAL_PRIORITY=1: the frame's job workers at normal priority, as before 2026-12-10 (to compare) | Loading and hiccups while moving, 2026-12-10 (agent "hitch") |
| `VIBE_JOBS_OLD_WAIT` | `engine/jobs.cpp` | VIBE_JOBS_OLD_WAIT=1: a thread that waits for its frame jobs yields after 64 turns, as before 2026-12-10 (to compare) | Loading and hiccups while moving, 2026-12-10 (agent "hitch") |
| `VIBE_JOIN_SHOTS` | `engine/vk_engine/places/join_shots.cpp` | VIBE_JOIN_SHOTS=<light>[:<prefix>[:<only>[:<views>]]]: the road joins' pictures and numbers (the top of join_shots.cpp; tools/dev/joins.sh) | Road joins, fifth look: measured (2026-12-04) |
| `VIBE_LAMPS_OLD` | `engine/vk_engine/core/descriptors.cpp`, `engine/vk_engine/fx.cpp` | the nearest few lamps lit it). VIBE_LAMPS_OLD=1: as it was (8 from 220 m), to compare. | Cars: the dial, turbo, a passenger, street lamps (2026-11-23, night 2) |
| `VIBE_LAMP_DN` | `engine/vk_engine/render/lamp_denoise.cpp` | VIBE_LAMP_DN=0: the lamps' shadow filter off (the lighting as before) | The lamps' shadow filter (2026-12-10): one shadow ray a lamp, smoothed as a share |
| `VIBE_LANDMARK_AT` | `engine/vk_engine/places/landmarks.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LANDMARK_TEST` | `engine/vk_engine/places/landmarks.cpp` | part of the level: the test tower is made only when asked for, VIBE_LANDMARK_TEST=1) |  |
| `VIBE_LASER_BOLT` | `engine/vk_engine/player/combat.cpp` | segment from the muzzle to where it stopped. The rifle keeps its ballistics. VIBE_LASER_BOLT=1: the old bolt. | Small things (2026-11-22) |
| `VIBE_LAWN_RM` | `engine/vk_engine/nature/plant_gpu.cpp` |  | Levels of detail and shader builds |
| `VIBE_LEAF_SHADE_OLD` | `engine/vk_engine/render/light_port.cpp` |  | Shores: bank strip, shore kit, calm margins; shaded grass; the stream's seam (2026-11-26, night 2) |
| `VIBE_LENS_LOWRES` | `engine/vk_engine/render/glass.cpp` |  | Breakable glass, and the lenses of the sights (2026-11-26) |
| `VIBE_LIGHTS_EXACT` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LIGHTS_NO_CARS` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LIGHTS_NO_PAD` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LIGHTS_NO_WINDOWS` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LIGHT_SPRITE_FAR` | `engine/vk_engine/render/lights.cpp` | the band where a light turns into a sprite as seen from the eye (VIBE_LIGHT_SPRITE_FAR=m: its far edge) | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LITE_TERRAIN` | `engine/vk_engine/render/world_render.cpp` | VIBE_LITE_TERRAIN=1: look at the first-start build | First start: shaders compile while you play |
| `VIBE_LIVE_BUDGET` | `engine/world_sound.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LIVE_DUMP` | `engine/live_engine.cpp` |  | The driven car's voice: cabin, shifts, limiter, pops, start and stop, the road, the echo (2026-12-12, agent "carsnd") |
| `VIBE_LIVE_ENGINES` | `engine/world_sound.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LIVE_OLD_SYNTH` | `engine/live_engine.cpp` | VIBE_LIVE_OLD_SYNTH=1: live engines through the simulator's own synthesiser thread (before 2026-12-12), to compare cost and gaps | The driven car's voice: cabin, shifts, limiter, pops, start and stop, the road, the echo (2026-12-12, agent "carsnd") |
| `VIBE_LOADER_FIRST` | `engine/vk_engine/loader_screen.cpp` |  | The loading screen (2026-12-03) |
| `VIBE_LOADER_FPS` | `engine/vk_engine/loader_screen.cpp` |  | The loading screen (2026-12-03) |
| `VIBE_LOADER_LINGER` | `engine/vk_engine/loader_screen.cpp` | VIBE_LOADER_LINGER=<seconds>: the loading screen stays that long after the work is done (to watch the clips take turns) | The loading screen (2026-12-03) |
| `VIBE_LOADER_SEED` | `engine/vk_engine/loader_early.cpp` | VIBE_LOADER_SEED=<n>: the clips in a fixed order (else a new shuffle every start) | The loading screen (2026-12-03) |
| `VIBE_LOADER_SEQ` | `engine/vk_engine/loader_early.cpp` | VIBE_LOADER_SEQ=<prefix>: every painted picture to <prefix>.NNNNN.ppm, its time (s) on a line of <prefix>.txt (trailer captures) |  |
| `VIBE_LOADER_SHOT` | `engine/vk_engine/loader_screen.cpp` | VIBE_LOADER_SHOT=<file.ppm>: the loading screen's last picture to a file | The loading screen (2026-12-03) |
| `VIBE_LOADER_STILL` | `engine/vk_engine/loader_early.cpp` |  | The loading screen (2026-12-03) |
| `VIBE_LOADER_VULKAN` | `engine/vk_engine/loader_early.cpp` |  | The loading screen (2026-12-03) |
| `VIBE_LOD_ERROR_ONLY` | `engine/vk_engine/part_lod.h` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOD_QUALITY` | `engine/vk_engine/part_lod.h` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_AA` | `engine/vk_engine/vehicles/aa.cpp` | VIBE_LOG_AA=1: every burst (how far, the lead's time of flight) and every hit. | Weapons, deaths, aircraft, the rocket on the network (2026-11-27) |
| `VIBE_LOG_AIR` | `engine/vk_engine/vehicles/air_combat.cpp` | VIBE_LOG_AIR=1: the gun, bombs, flares, missiles, damage, the AA sites | The flown aircraft's systems, weapons and the AA's fire at it (2026-12-04) |
| `VIBE_LOG_AIRFIELD` | `engine/vk_engine/places/airfield.cpp` |  | The airfield: a military airbase in the green valley north of the river (2026-11-27) |
| `VIBE_LOG_AMBIENT` | `engine/vk_engine/sound_env.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_AUDIO_COST` | `engine/vk_engine/jeep.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_LOG_BAR_HANDS` | `engine/vk_engine/npc_world.cpp` |  | Nadia speaks as a MetaHuman (2026-12-08, agent "nadia") |
| `VIBE_LOG_BEACH` | `engine/vk_engine/places/beach.cpp`, `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/beach_music.cpp` | what was placed; with the NPC world: who is on the beach and what they do | Second pass (2026-12-06, evening): cars, lying down, music, the night, detail |
| `VIBE_LOG_BIG_ALLOC` | `engine/big_alloc_log.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_LOG_BLAST` | `engine/vk_engine/terrain/blast_dirt.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_BLOOD` | `engine/vk_engine/render/blood_fluid_gpu.cpp`, `engine/vk_engine/people/npc_hits.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_LOG_BOLT` | `engine/vk_engine/player/combat.cpp`, `engine/vk_engine/car_shot.cpp` |  | Small things (2026-11-22) |
| `VIBE_LOG_BOMB` | `engine/vk_engine/fx.cpp` | VIBE_LOG_BOMB=1: a bomb stopped by a building's shell (where) | Sparks of a shot, a bomb on a roof, a crater in paving (2026-12-04) |
| `VIBE_LOG_BRAKE` | `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_LOG_BREAK` | `engine/vk_engine/places/roadside_break.cpp` | VIBE_LOG_BREAK=1: every break, the car's loss, the piece's way to rest | What breaks beside the road: signs, lamps, posts, the track's boards and bales (2026-12-04) |
| `VIBE_LOG_BUS` | `engine/vk_engine/places/rocket.cpp` |  | People and cars that live their own life: the NPC engine (2026-11-24) |
| `VIBE_LOG_CAGE` | `engine/physics_world.cpp` |  | Cars driven by the cage (2026-11-27, plan F) |
| `VIBE_LOG_CARRY` | `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_LOG_CARS` | `engine/vk_engine/jeep.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_CAR_DAMAGE` | `engine/vk_engine/car_damage.cpp`, `engine/vk_engine/car_shot.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_CAR_RIDE` | `engine/vk_engine/jeep.cpp` |  | Cars driven by the cage (2026-11-27, plan F) |
| `VIBE_LOG_CAR_SOUND` | `engine/vk_engine/jeep.cpp` |  | Car sound (2026-11-25) |
| `VIBE_LOG_CAR_SURFACE` | `engine/vk_engine/jeep.cpp` |  | Cars: off-road springs, grip by the ground; damage - scratches, pieces that come off, dents (2026-11-27) |
| `VIBE_LOG_CAR_TRUTH` | `engine/net/net.cpp`, `engine/vk_engine/jeep.cpp`, `engine/vk_engine/net/multiplayer.cpp` | VIBE_LOG_CAR_TRUTH: a shot leaves - on the PC's steady clock; take_events logs when another copy plays it | Remote cars: where they really are, which car it is, whose sky (2026-12-05) |
| `VIBE_LOG_CAR_WATER` | `engine/vk_engine/jeep.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_LOG_CAST` | `engine/vk_engine/player_body.cpp` | VIBE_LOG_CAST=<0/1>: the self-check of who is drawn, off / on (on by itself in a test run) | The dress rules: who is seen where in what; the cast's self-check (2026-12-10, agent "castfix") |
| `VIBE_LOG_CHR_OCCL` | `engine/vk_engine/render/chr_occl.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_LOG_CLIFFS` | `engine/vk_engine/nature/rock_cliffs.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_LOG_COMMUTE` | `engine/vk_engine/npc_world.cpp` | VIBE_LOG_COMMUTE=1: the commuters' routes as they are planned, cars stuck, and every 600 frames a census | The commuters: cars that drive to the tower, park, and go in (2026-12-01) |
| `VIBE_LOG_CORPSE_OBST` | `engine/vk_engine/people/ragdoll.cpp` |  | Weapons, deaths, aircraft, the rocket on the network (2026-11-27) |
| `VIBE_LOG_CORPSE_WATER` | `engine/vk_engine/people/ragdoll.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_LOG_CPU_STALL` | `engine/cpu_prof.cpp` | VIBE_LOG_CPU_STALL=<ms>: list a frame whose one frame-thread section took that long (GPU waits and workers not counted) | Video memory and RAM, and loading stalls (2026-12-05) |
| `VIBE_LOG_CRASHFX` | `engine/vk_engine/car_crashfx.cpp` | every crash-spectacle event (wheel off, pane, fire), the cost every 300 frames | Crash spectacle: wheels off, glass, sparks, engine fires (2026-12-05) |
| `VIBE_LOG_CROSSINGS` | `engine/vk_engine/places/crossings.cpp` | VIBE_LOG_CROSSINGS=1: every 30 s a line per crossing that was used - walked over, cars held, the longest waits, stuck | Kestrel Court's traffic, lights and crossings (2026-12-10, agent "cross") |
| `VIBE_LOG_CROWD` | `engine/vk_engine/npc_world.cpp` | VIBE_LOG_CROWD | The crowd: running from shots, hiding, gathering round a body (2026-12-01) |
| `VIBE_LOG_CUT` | `engine/vk_engine/places/world.cpp` |  | The water reviewed (2026-11-26, late) |
| `VIBE_LOG_DECALS` | `engine/vk_engine/render/gpu_decals.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_LOG_DOORS` | `engine/vk_engine/places/doors.cpp` | VIBE_LOG_DOORS: what every door near the eye does, who moved it, and the sound that starts | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_LOG_DRESS` | `engine/vk_engine/npc_world.cpp` | VIBE_LOG_DRESS=1: a line when a beach guest changes, where and why | The dress rules: who is seen where in what; the cast's self-check (2026-12-10, agent "castfix") |
| `VIBE_LOG_ENTRY` | `engine/vk_engine/car_entry.cpp` |  | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_LOG_ENV` | `engine/vk_engine/render/environment.cpp` | VIBE_LOG_ENV=1: what the light is made of, every 60 frames (to find what differs between runs). | World sound and live engines (2026-11-30) |
| `VIBE_LOG_EXPOSURE` | `engine/vk_engine/render/post_fx.cpp` |  | Post effects after the reference game (2026-11-26) |
| `VIBE_LOG_EYE` | `engine/vk_engine/render/world_render.cpp` | VIBE_LOG_EYE=1: every frame the eye as drawn (x, y), the body's lerped centre, the step ease and the feet's camera bob - stairs' smoothness (docs/ARCHITECTUR... | Stairs: the eye over steps, the ground under the way down (2026-12-08) |
| `VIBE_LOG_FACE` | `engine/vk_engine/people/face_morph.cpp` | VIBE_LOG_FACE=1: once a second the shaped faces, their weights, the pass's GPU time (people/face_morph.cpp) | People who look like people; what people carry (2026-11-27) |
| `VIBE_LOG_FEET` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/places/world.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_LOG_FLOAT` | `engine/vk_engine/water/water_fx.cpp` |  |  |
| `VIBE_LOG_FRAME_MS` | `engine/vk_engine.cpp` | VIBE_LOG_FRAME_MS=<file>: every frame's number, wall time (ms) and the eye's height, a line each (a frame-time trace; use it with VIBE_TEST_REALTIME) | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_LOG_FRAME_TIMES` | `engine/cpu_prof.cpp` |  | Start-up: the timeline and what was done about it (2026-12-04) |
| `VIBE_LOG_GARDEN` | `engine/vk_engine/places/garden_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_GATES` | `engine/vk_engine/places/gates.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_GLASS` | `engine/vk_engine/render/glass.cpp` |  | Breakable glass, and the lenses of the sights (2026-11-26) |
| `VIBE_LOG_GPU_HITCH` | `engine/vk_engine/core/setup.cpp` |  | Woods and fast travel (2026-12-05, "forest"): measured on the owner's path, then fixed where the time was |
| `VIBE_LOG_GRASS` | `engine/vk_engine/nature/plant_gpu.cpp`, `engine/vk_engine/render/world_render.cpp` | VIBE_LOG_GRASS=1: GPU grass instances / triangles per kind and level once a second, GPU marks per kind (w_g_*, c_place_*) | Levels of detail and shader builds |
| `VIBE_LOG_GRASS_ROOT` | `engine/vk_engine/game_loop_test.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_LOG_GRIP` | `engine/vk_engine/player_body.cpp` | VIBE_LOG_GRIP=1: the held hands' fingers (as the animator made them and as drawn) and the held weapon's bore against the crosshair's point, every 250 frames | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_LOG_GROUND_FX` | `engine/vk_engine/terrain/ground_fx.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_LOG_GROUND_SHAPES` | `engine/vk_engine/terrain/ground_shapes.cpp` | VIBE_LOG_GROUND_SHAPES=1: a line each time the ground shapes' windows round the camera are made again - shapes, bytes, microseconds | Step H: ground shapes by cell - no list in the shader (2026-12-09, agent "shapes") |
| `VIBE_LOG_GROUND_SUN` | `engine/vk_engine/render/ground_sun.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_LOG_GUNSFX` | `engine/vk_engine/player/gun_audio.cpp`, `engine/vk_engine/sound_env.cpp` | VIBE_LOG_GUNSFX=1: each shot heard (distance, echo, the layers' gains, level, delay, what is between), each pass-by, the surroundings each second; =2 also, o... | Weapon sounds: gunshots by distance and surroundings, bullets going past (2026-12-11, agent "gunsfx") |
| `VIBE_LOG_HEIGHTS` | `engine/vk_engine/player/tps.cpp` | VIBE_LOG_HEIGHTS=1: how tall the player stands against the people drawn near (by numbers). | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_LOG_HIGHWAY` | `engine/vk_engine/places/highway_furniture.cpp`, `engine/vk_engine/places/rocket.cpp` |  | Highways: roads from a line (2026-11-22) |
| `VIBE_LOG_HITS` | `engine/vk_engine/car_hits.cpp` |  | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_LOG_HOME_ROCKS` | `engine/vk_engine/nature/rock_formations_gpu.cpp` | where they are, for a test shot | World sound and live engines (2026-11-30) |
| `VIBE_LOG_INIT` | `engine/vk_engine.cpp`, `engine/vk_engine/jeep.cpp`, `engine/vk_engine/loader_screen.cpp` +3 |  | The loading screen (2026-12-03) |
| `VIBE_LOG_JAM` | `engine/vk_engine/people/vehicle_space_world.cpp` | VIBE_LOG_JAM=1: the jam meter's line every 10 s of NPC time ([jam] hole at ...: queue, longest wait now, longest ever) | The jam ladder: nobody waits for ever at a hole (2026-12-05) |
| `VIBE_LOG_JEEP` | `engine/vk_engine/jeep.cpp` | VIBE_LOG_JEEP: every change of gear - from which engine speed, at what road speed, how hard the pedal was down | The jeep (2026-11-22) |
| `VIBE_LOG_JEEP_CAM` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_LOG_JEEP_NET` | `engine/vk_engine/jeep.cpp` |  | Cars: drawn between physics steps, and on the network (2026-11-23, night) |
| `VIBE_LOG_JETS_EVERY` | `engine/vk_engine/vehicles/spacejets.cpp` | VIBE_LOG_JETS_EVERY=<s>: the [jets] trace of every aircraft in the air this often (default 10 s) | Air traffic: a plane once in a while (2026-12-08) |
| `VIBE_LOG_JET_MIX` | `engine/vk_engine/vehicles/pilot.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_LAMPS` | `engine/vk_engine/car_lamps.cpp`, `engine/vk_engine/core/descriptors.cpp`, `engine/vk_engine/fx.cpp` +1 | VIBE_LOG_LAMPS=1: where they stand and which way the road runs there - for test views | Cars: the dial, turbo, a passenger, street lamps (2026-11-23, night 2) |
| `VIBE_LOG_LANDING` | `engine/vk_engine/car_damage.cpp` | every landing of the driven car: how fast it met the ground, what the body met and what was dealt (car_landing.h) | Landings: what a jump costs (2026-12-05) |
| `VIBE_LOG_LANDMARKS` | `engine/vk_engine/places/landmarks.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_LANE` | `engine/vk_engine/places/lane_edge.cpp` |  | The lane's dry-stone wall and the river's plants (2026-11-25, late) |
| `VIBE_LOG_LENS` | `engine/vk_engine/render/lens_fx.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_LOG_LIE` | `engine/vk_engine/people/ragdoll.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_LOG_LIGHTS` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LOG_LIMBS` | `engine/vk_engine/people/limb_guard.cpp` | VIBE_LOG_LIMBS=1: the limb guard's cost and work, every 600 frames | People: the plate at the neck, flickering skin, lying down (2026-12-06, night) |
| `VIBE_LOG_LOADER` | `engine/vk_engine/loader_early.cpp` | VIBE_LOG_LOADER=1: a log line for every clip that takes a panel | The loading screen (2026-12-03) |
| `VIBE_LOG_LOD_AUDIT` | `engine/vk_engine/render/part_impostor.cpp` | VIBE_LOG_LOD_AUDIT=1: every 1200 frames, per building / list: parts, levels, triangles whole and coarsest, far-card candidates | World sound and live engines (2026-11-30) |
| `VIBE_LOG_LOOK` | `engine/vk_engine/game_loop_test.cpp` | VIBE_LOG_LOOK=<metres>: the spacing of the grid of ground heights; 20 m when it is just set | The service station on the coast highway (2026-11-24) |
| `VIBE_LOG_LP` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LOG_LYING` | `engine/vk_engine/npc_world.cpp` | VIBE_LOG_LYING=1: who lies on a sunbed or a towel near the eye, every 300 frames - the elbows and wrists after each step of the drawn pose, in the bed's fram... | People: the plate at the neck, flickering skin, lying down (2026-12-06, night) |
| `VIBE_LOG_MAP` | `engine/vk_engine/ui/ui_map.cpp` | VIBE_LOG_MAP=1: the map's bakes (how long, how large) and what it gathered from the world | The map: a minimap and the full map on M (2026-12-07) |
| `VIBE_LOG_MBRICKS` | `engine/vk_engine/player/mbricks_player.cpp` | VIBE_LOG_MBRICKS=1: once a second what the player's MotionBricks does (state, weight, buffered seconds, call times, frame-thread cost) | `src/engine/vk_engine/` by topic |
| `VIBE_LOG_MBRICKS_HIPS` | `engine/vk_engine/player/mbricks_player.cpp` | VIBE_LOG_MBRICKS_HIPS=<file>: every frame the time, the wish, the drawn body's hips (world) and MotionBricks' weight and hand-overs, for the response times | `src/engine/vk_engine/` by topic |
| `VIBE_LOG_MEDIC` | `engine/vk_engine/people/medic_world.cpp` | VIBE_LOG_MEDIC / VIBE_LOG_ROADFIT: every line end and what it joins, and the check that every edge lies on asphalt | The hospital and the ambulances (2026-12-01) |
| `VIBE_LOG_MEM` | `engine/vk_engine.cpp`, `engine/vk_engine/places/world.cpp` | VIBE_LOG_MEM=<n>, n >= 30: every n frames instead. | First start: shaders compile while you play |
| `VIBE_LOG_MESH_COOK` | `game/level.cpp` |  | Start-up: the timeline and what was done about it (2026-12-04) |
| `VIBE_LOG_MESH_LOD` | `engine/vk_engine/places/castle_mesh.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_NAV` | `engine/vk_engine/people/nav_glue.cpp` | VIBE_LOG_NAV=1: every tile's build time and a line of the nav's costs every 10 s | Navigation (2026-12-10; `src/nav`, `vk_engine/people/nav_glue.cpp`) |
| `VIBE_LOG_NET` | `engine/vk_engine/net/net_audit.cpp`, `engine/vk_engine/places/station_detail.cpp` |  | `src/engine/vk_engine/` by topic |
| `VIBE_LOG_NET_CAR` | `engine/net/net.cpp` |  | Cars: drawn between physics steps, and on the network (2026-11-23, night) |
| `VIBE_LOG_NF` | `engine/vk_engine/nature/veg_stream.cpp` |  | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_LOG_NPC` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/people/npc_hits.cpp` | and the moments somebody begins to sit down, get up, get in or out | People and cars that live their own life: the NPC engine (2026-11-24) |
| `VIBE_LOG_NPC_ANIM` | `engine/vk_engine/npc_anim_log.h` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_LOG_NPC_ARMS` | `engine/vk_engine/npc_world.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_LOG_NPC_BODY` | `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_LOG_NPC_COST` | `engine/vk_engine/npc_world.cpp` |  | `src/engine/vk_engine/` by topic |
| `VIBE_LOG_NPC_FLOAT` | `engine/vk_engine/npc_world.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_LOG_NPC_GROUND` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_LOG_NPC_ODD` | `engine/vk_engine/npc_world.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_LOG_NPC_SMOOTH` | `engine/vk_engine/npc_world.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_LOG_NPC_TURN` | `engine/vk_engine/npc_world.cpp` | VIBE_LOG_NPC_TURN=1: what the NPC bodies' way ahead costs, and a walker's whole animation update (every 600 frames) | Turning corners: a walker's way as a curve, and WalkAhead (2026-12-11, agent "turns") |
| `VIBE_LOG_OBJECTS` | `engine/vk_engine/places/objects.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_OFF_CPU` | `engine/thread_prio.cpp` | VIBE_LOG_OFF_CPU=<ms>: a watched stretch (tlas, +physics, the frame) that took that long logs how much of it its thread was running - the rest it waited or w... | Frame hitches on a busy machine: `tlas`, `+physics`, the traced trees (2026-12-10, agent "hitch", second part) |
| `VIBE_LOG_OVERLAP` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/people/vehicle_space_world.cpp` |  | One space for every vehicle: no vehicle passes through another (2026-12-01) |
| `VIBE_LOG_OVERLAP_DRAWN` | `engine/vk_engine/people/vehicle_space_world.cpp` | VIBE_LOG_OVERLAP_DRAWN=1: vehicles whose DRAWN outlines overlap (the views, not the space) - every pair as it begins, and a census | Tow trucks that ghost (item 26) |
| `VIBE_LOG_OWN_ENGINE` | `engine/vk_engine/jeep.cpp` | VIBE_LOG_OWN_ENGINE=1: the driven car's engine rules ten times a second (phase, gear, rpm, spark, limiter, pops, boost, cabin) with the recording's sample | The driven car's voice: cabin, shifts, limiter, pops, start and stop, the road, the echo (2026-12-12, agent "carsnd") |
| `VIBE_LOG_PAD` | `engine/vk_engine/player/aim_assist.cpp`, `engine/window.cpp` | VIBE_LOG_PAD=1: what the controller's table of the mode made of the pad, twice a second | People: shot bodies that flew, empty hands, a bed, the officer at a scene (2026-12-05, protocol 35) |
| `VIBE_LOG_PAINT` | `engine/vk_engine/render/paint.cpp` |  | Painted markings (2026-12-11) |
| `VIBE_LOG_PARTICLES` | `engine/vk_engine/gpu_particles_gpu.cpp` |  | GPU particles (2026-12-01) |
| `VIBE_LOG_PART_CULL` | `engine/vk_engine/render/mesh_part_cull.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_LOG_PART_IMP` | `engine/vk_engine/render/part_impostor.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_LOG_PART_RECORD` | `engine/vk_engine/places/castle_mesh.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_LOG_PHYS` | `engine/physics_world.cpp`, `engine/vk_engine/places/world.cpp` |  | Static colliders by cell (2026-12-01) |
| `VIBE_LOG_PIERS` | `engine/vk_engine/nature/rock_formations_gpu.cpp`, `engine/vk_engine/water/water_fx.cpp` | VIBE_LOG_PIERS=1: every 5 s the stones the water parts round within 25 m of the eye (and how many in all) |  |
| `VIBE_LOG_PILE` | `engine/vk_engine/npc_world.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_LOG_PILOT` | `engine/vk_engine/vehicles/pilot.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_PLACE` | `engine/vk_engine/places/package_stream.cpp`, `engine/vk_engine/places/place_packages.cpp`, `engine/vk_engine/places/residential.cpp` | VIBE_LOG_PLACE=<id>[,<id>..]: those streamed place packages' streaming and every change of what is drawn of them, with part and triangle counts (`all`: every... | In the engine |
| `VIBE_LOG_PLACES` | `engine/vk_engine/places/castle_mesh.cpp` |  | Places stream (2026-12-04, second round of the start-up work) |
| `VIBE_LOG_PLACE_COST` | `engine/vk_engine/places/package_stream.cpp` | VIBE_LOG_PLACE_COST=1: every 600 frames what the streamed place packages cost the frame thread (microseconds a frame), how many are within reach, how many th... | Step 2: nothing far away costs at start-up; packages are found by coordinates |
| `VIBE_LOG_PLAN` | `engine/vk_engine/people/security_world.cpp` |  | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_LOG_POWER` | `engine/vk_engine/places/power_lines.cpp`, `engine/vk_engine/places/power_station.cpp` | VIBE_LOG_POWER=1: the station's streaming, the lines' towers and spans, what the wires cost a frame | The power station and the power lines (2026-12-06) |
| `VIBE_LOG_PRIMS` | `engine/vk_engine/core/prim_stats.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_QUARRY` | `engine/vk_engine/places/quarry.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_LOG_RACE` | `engine/vk_engine/places/race_game.cpp` | VIBE_LOG_RACE=1: the mini game's phases, every lap, a car put back, the crew's steps, the results | Mini games: the start circle, and the dirt track's race with its pit and crew (2026-12-06) |
| `VIBE_LOG_RAG_FLY` | `engine/vk_engine/people/ragdoll.cpp`, `engine/vk_engine/npc_world.cpp` |  | Animation round 5 (2026-12-09, agent "anim5"): shot bodies thrown by their reaction clip, small people, arms in the air, the player's height |
| `VIBE_LOG_RECOIL` | `engine/vk_engine/player/combat.cpp` |  | Weapons, deaths, aircraft, the rocket on the network (2026-11-27) |
| `VIBE_LOG_REGIONS` | `engine/vk_engine/terrain/regions.cpp` |  | 5. Authoring |
| `VIBE_LOG_RIVER` | `engine/vk_engine/water/river_stream.cpp`, `engine/vk_engine/water/water_fx.cpp` |  | The lane's dry-stone wall and the river's plants (2026-11-25, late) |
| `VIBE_LOG_RIVER_SECTION` | `engine/vk_engine/game_loop_test.cpp` |  | The river reviewed: a natural channel - pools and riffles, point bars, cut banks, boulders by the bends (2026-11-27) |
| `VIBE_LOG_ROADFIT` | `engine/vk_engine/people/medic_world.cpp` | VIBE_LOG_MEDIC / VIBE_LOG_ROADFIT: every line end and what it joins, and the check that every edge lies on asphalt | The hospital and the ambulances (2026-12-01) |
| `VIBE_LOG_ROAD_PROBE` | `engine/vk_engine/places/highway_furniture.cpp` | VIBE_LOG_ROAD_PROBE=1: once, every road walked - the land as drawn against the road's surface, and steps under a car's wheels (bridges.cpp road_probe_log) | Roads round of 2026-12-05: bridge ends, decks as the physics feels them, the ramps' gaps, dirt roads, tyre tracks |
| `VIBE_LOG_ROCKET_NET` | `engine/vk_engine/places/rocket.cpp` |  | Weapons, deaths, aircraft, the rocket on the network (2026-11-27) |
| `VIBE_LOG_ROCKS` | `engine/vk_engine/nature/rock_formations.cpp`, `engine/vk_engine/nature/rock_formations_gpu.cpp`, `engine/vk_engine/nature/rock_cliffs.cpp` +3 | Test aid: VIBE_LOG_ROCKS=1 lists the larger boulders near the castle. | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_LOG_SANDSTONE` | `engine/vk_engine/nature/rock_sandstone.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_LOG_SCREE` | `engine/vk_engine/nature/scree_stream.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_LOG_SEA_GRID` | `engine/vk_engine/water/water_grid.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_LOG_SEA_LIFE` | `engine/vk_engine/nature/plant_gpu.cpp` |  | The sea's shore and life: seaweed, the tidal zone, the strand line, gulls, fish (2026-12-01) |
| `VIBE_LOG_SEA_ROCKS` | `engine/vk_engine/nature/rock_formations.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_LOG_SECURITY` | `engine/vk_engine/people/security_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_SHADOW_CACHE` | `engine/vk_engine/render/sun_shadow.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_LOG_SHADOW_CUT` | `engine/vk_engine/render/sun_shadow.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_LOG_SHAKE` | `engine/vk_engine/render/world_render.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_SHARKS` | `engine/vk_engine/people/sharks.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_SHOP` | `engine/vk_engine/places/shop_goods.cpp` |  | The mart's goods (2026-11-27) |
| `VIBE_LOG_SIGNALS` | `engine/vk_engine/places/signals.cpp` |  | Traffic lights at the airfield's mouth (item 20) |
| `VIBE_LOG_SIGNS` | `engine/vk_engine/places/highway_furniture.cpp` |  | Highways: roads from a line (2026-11-22) |
| `VIBE_LOG_SIREN` | `engine/vk_engine/people/vehicle_space_world.cpp` |  | One space for every vehicle: no vehicle passes through another (2026-12-01) |
| `VIBE_LOG_SIT` | `engine/vk_engine/player/seat.cpp` | VIBE_LOG_SIT=1: sitting down, getting up, the stand place, the seats held for the players | The player on a seat: chairs, bar stools, sunbeds, towels (2026-12-10, agent "sit"; protocol 53) |
| `VIBE_LOG_SLEEP` | `engine/vk_engine/player/sleep.cpp` | VIBE_LOG_SLEEP=1: say each phase of lying down, the night and getting up | People: shot bodies that flew, empty hands, a bed, the officer at a scene (2026-12-05, protocol 35) |
| `VIBE_LOG_SMOKE` | `engine/vk_engine/car_smoke.cpp`, `engine/vk_engine/smoke_volume.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_LOG_SOLVER` | `engine/vk_engine/water/water_solver.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_LOG_SOUND_CURVE` | `engine/vk_engine/jeep.cpp` | VIBE_LOG_SOUND_CURVE=1: the curves as a table (the one in docs/ARCHITECTURE.md "Sound in space"). | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_LOG_SOUND_OCCL` | `engine/audio.cpp`, `engine/vk_engine/sound_env.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_LOG_SOUND_SPACE` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/sound_env.cpp` | - a pass-by read as numbers (VIBE_LOG_SOUND_SPACE=<n>, n > 1: every n-th frame; 1: every tenth). | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_LOG_SPARKS` | `engine/vk_engine/player/combat.cpp` | VIBE_LOG_SPARKS=1: each strike's sparks (material, count, speed, streak length) | Sparks of a shot, a bomb on a roof, a crater in paving (2026-12-04) |
| `VIBE_LOG_SPEAK_BODY` | `engine/vk_engine/player_body.cpp` | VIBE_LOG_SPEAK_BODY=1: while the player says a line in a talk, every 6 frames his stress, the nod and tilt (degrees), the move asked for and the animator's g... | Brows that are brows; the player's body speaks; the soldier's jaw (2026-12-10, agent "brows") |
| `VIBE_LOG_SPRAY` | `engine/vk_engine/water/water_spray.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_LOG_SPREAD` | `engine/vk_engine/player/combat.cpp` |  | "I want to change ..." -> open this |
| `VIBE_LOG_STATION` | `engine/vk_engine/places/station_detail.cpp` |  | Fine detail and music (2026-12-03) |
| `VIBE_LOG_STEPS` | `engine/vk_engine/core/game_loop.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_STORY` | `engine/vk_engine/story/story.cpp` | VIBE_LOG_STORY=1: a story scene logs its camera and actors once a second | Story and cutscenes (2026-12-10, agent "intro") |
| `VIBE_LOG_STREAM` | `engine/vk_engine/water/water_fx.cpp`, `engine/water_course.cpp` |  | The stream, running water, rocks in the water (2026-11-26, later) |
| `VIBE_LOG_STREAM_BANKS` | `engine/vk_engine/places/world.cpp` |  | White water as lace, the stream's banks, the bed from scanned sets (2026-11-26, late) |
| `VIBE_LOG_STUCK` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/npc_world.cpp` | VIBE_OLD_LEVEL=1: as before. VIBE_LOG_STUCK=1 says each car the old rule would have put under a deck. | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_LOG_SUN_HZ` | `engine/vk_engine/render/sun_horizon.cpp` |  | White water as lace, the stream's banks, the bed from scanned sets (2026-11-26, late) |
| `VIBE_LOG_SURF_WEIGHT` | `engine/vk_engine/water/water_fx.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_LOG_SWAY` | `engine/vk_engine/people/sway_people.cpp` | VIBE_LOG_SWAY=1: every 300 frames how many people's cloth and hair were simulated / carried, and the CPU time | Sway: loose cloth and long hair on spring bones (2026-12-09, agent "sway") |
| `VIBE_LOG_TABLE_HANDS` | `engine/vk_engine/npc_world.cpp` | who has a top before him: a table, a counter, a desk; the bar's keeper and who rests his hands also with the guard off | Animation round 3 (2026-12-09, agent "anim3"): an arm that snapped under a table, shot people "flying", the player in a talk |
| `VIBE_LOG_TALK` | `engine/vk_engine/people/talk.cpp` | VIBE_LOG_TALK: what the plain shot sees | Talking to people (2026-12-07) |
| `VIBE_LOG_TALK_ARMS` | `engine/vk_engine/people/talk_arms_log.h` | VIBE_LOG_TALK_ARMS=<metres>: arm joint speeds (peak, p95), clip changes and gestures per minute of who stands still that near, every 5 s | Calm talk (2026-12-08, agent "calm") |
| `VIBE_LOG_TAXI` | `engine/vk_engine/people/taxi_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_TERRAIN_BAKE` | `engine/vk_engine/terrain/terrain_bake.cpp` | VIBE_LOG_TERRAIN_BAKE: the running hash after each group of inputs, so a change can be NAMED | Levels of detail and shader builds |
| `VIBE_LOG_TERRAIN_PATCHES` | `engine/vk_engine/terrain/terrain_patches.cpp` |  | Levels of detail and shader builds |
| `VIBE_LOG_TEX_CACHE` | `engine/tex_cache.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_LOG_TEX_MEM` | `engine/texture.cpp` |  | A release ships packed assets (2026-12-01) |
| `VIBE_LOG_TEX_STREAM` | `engine/vk_engine/core/tex_stream_gpu.cpp` |  | Texture streaming |
| `VIBE_LOG_TLAS` | `engine/vk_engine/render/rt.cpp`, `engine/vk_engine/places/castle_mesh.cpp` | VIBE_LOG_TLAS: where each source's parts end in the list, for the line "mesh parts' geometry by source" | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_LOG_TPS` | `engine/vk_engine/player/tps.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_LOG_TRACK` | `engine/vk_engine/places/race_track.cpp` | VIBE_LOG_TRACK=1: the race track's pieces and tiles in the log | The dirt race track (2026-12-04) |
| `VIBE_LOG_TRACKS` | `engine/vk_engine/render/post_fx.cpp`, `engine/vk_engine/terrain/grass_trail.cpp` | VIBE_LOG_TRACKS=1: every 120 frames the tracks' stamps - bodies, wheel stamps, the nearest car's speed (soil marks) | People: shot bodies that flew, empty hands, a bed, the officer at a scene (2026-12-05, protocol 35) |
| `VIBE_LOG_TRAFFIC` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/places/signals.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_TYRES` | `engine/vk_engine/places/tyre_walls.cpp` | VIBE_LOG_TYRES=1: the tyre walls' wakes, breaks, rests, resets and what a car lost to them | The race track's tyre walls: loose tyres (2026-12-05, protocol 38) |
| `VIBE_LOG_VAULT` | `game/player.cpp` | VIBE_LOG_VAULT=1: on stderr, while sprinting, why the player's vault did or did not begin (game/vault.h find_vault's reason) | `src/engine/vk_engine/` by topic |
| `VIBE_LOG_VEG` | `engine/world_props.cpp` | triangles of every tree / bush type, per detail bucket | Levels of detail and shader builds |
| `VIBE_LOG_VEGLOD` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_LOG_VRAM` | `engine/vk_engine.cpp`, `engine/vk_engine/core/mem_log.cpp`, `engine/vk_engine/render/mesh_part_cull.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_LOG_VRAM_TOP` | `engine/vk_engine/core/mem_log.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_LOG_WALK` | `engine/vk_engine/core/game_loop.cpp` |  | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_LOG_WANTED` | `engine/vk_engine/people/wanted_world.cpp` | VIBE_LOG_WANTED=1: every 2 s each wanted player, the units, the shots | Wanted: stars, the police hunt, armed people who fire (2026-12-10, agent "wanted") |
| `VIBE_LOG_WATER` | `engine/vk_engine/water/water_fx.cpp` |  | The water reviewed (2026-11-26, late) |
| `VIBE_LOG_WATER_SIM` | `engine/vk_engine/water/water_sim.cpp` |  |  |
| `VIBE_LOG_WEATHER` | `engine/vk_engine/places/weather_shelter.cpp`, `engine/vk_engine/render/environment.cpp` | VIBE_LOG_WEATHER=1: the weather on surfaces once a second | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_LOG_WM_CACHE` | `engine/vk_engine/core/wm_cache.cpp` |  |  |
| `VIBE_LOG_WORKS` | `engine/vk_engine/people/works_world.cpp` |  | The road works: the depot, the repair teams (2026-12-04) |
| `VIBE_LOG_WORLD_SOUND` | `engine/world_sound.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_LOG_WVEG` | `engine/vk_engine/nature/veg_stream.cpp` | VIBE_LOG_WVEG=1: every two seconds, what the streamed woods hold. | Levels of detail and shader builds |
| `VIBE_LP_BOUNCE_ALBEDO` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LP_CONTACT` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LP_FAR_AO` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LP_LAMP_PICK` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LP_LEAF_TINT` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LP_SCREEN_MARCH` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LP_SKY_RESCALE` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_LTM_PLAIN` | `engine/vk_engine/render/post_fx.cpp` | VIBE_LTM_PLAIN=1: local tone mapping by the exposure fusion's pyramid as before 2026-12-07 (a light band round dark things against the sky) instead of the ed... | Post effects after the reference game (2026-11-26) |
| `VIBE_LV_LAMPS` | `engine/vk_engine/render/light_vis.cpp` | 0: the lamps' pick not in the visibility pass - every pixel of the lighting pass chooses its lights itself (as before 2026-12-05 evening) | The visibility pass (2026-12-05): shadow and occlusion rays before the lighting, by tiles, at the quarter rate |
| `VIBE_LV_QUARTER` | `engine/vk_engine/render/light_vis.cpp` | 0 / 1: the visibility pass at the quarter rate (one pixel of each 2 x 2 a frame) off / on, whatever the setting lv_quarter | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_LV_TILES` | `engine/vk_engine/render/light_vis.cpp` | 0: the visibility pass off altogether (the lighting traces in its own pixels, as before 2026-12-05); 1: on at the full rate unless the quarter rate is on | The visibility pass (2026-12-05): shadow and occlusion rays before the lighting, by tiles, at the quarter rate |
| `VIBE_LYING_REST_FROM` | `engine/vk_engine/npc_world.cpp` | VIBE_LYING_REST_FROM=<frame>: somebody lying has the hands resting on the body / the bed only from that frame on (before: as until 2026-12-10; before / after... | People: the plate at the neck, flickering skin, lying down (2026-12-06, night) |
| `VIBE_MAP_UPLOAD_WAIT` | `engine/vk_engine/ui/ui_map.cpp` | VIBE_MAP_UPLOAD_WAIT=1: the old upload - the GPU drained, waited for (to compare) | Frame time round, 2026-12-08 (agent "fps1"): where a frame goes per scene, the trees, two kinds of hitch |
| `VIBE_MBRICKS_THREADS` | `anim/mbricks_planner.cpp` | VIBE_MBRICKS_THREADS=<n>: GGML's threads for the player's MotionBricks calls (default min(4, cores / 4), at least 1) | `src/engine/vk_engine/` by topic |
| `VIBE_MEADOW_MIN_PX` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_MEDIC_CAM` | `engine/vk_engine/people/medic_world.cpp` | VIBE_MEDIC_CAM=hold: the service stands still once the eye has been put by the work - a still to look at | The hospital and the ambulances (2026-12-01) |
| `VIBE_MEDIC_WOUND_ALL` | `engine/vk_engine/people/medic_world.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_MESH_LOD` | `engine/vk_engine/player_body.cpp` |  | MetaHuman people, stage 3d: hair in several groups, the bartender "nadia" (2026-12-08, agent "mh7") |
| `VIBE_MESH_LOD_PX` | `engine/vk_engine/part_lod.h` | VIBE_MESH_LOD_PX=<px>: the mesh levels' error allowed on the screen, over the setting mesh_lod_px | World sound and live engines (2026-11-30) |
| `VIBE_MESH_LOD_SHADOW` | `engine/vk_engine/part_lod.h` | VIBE_MESH_LOD_SHADOW=<x>: the sun map's level tolerance as a multiple of the camera's (1 = the camera's level) | World sound and live engines (2026-11-30) |
| `VIBE_MH` | `engine/vk_engine/player_body.cpp` | VIBE_MH=<0 none, 1 most, 2 all but uniforms>: MetaHuman people (settings people_mh) | MetaHuman people, stage 1: a man and a woman beside the old people (2026-12-08, agent "mh1") |
| `VIBE_MH_BARTENDER` | `engine/vk_engine/player_body.cpp` | VIBE_MH_BARTENDER=0: the bartender stays MakeHuman (by default she is her MetaHuman, nadia) | MetaHuman people, stage 3d: hair in several groups, the bartender "nadia" (2026-12-08, agent "mh7") |
| `VIBE_MH_ID` | `engine/vk_engine/player_body.cpp` | VIBE_MH_ID=<identity>: every MetaHuman person is that one of the cast (the cast sheet's pictures) | MetaHuman people, stage 3b: dressed properly, their own colours (2026-12-08, agent "mh4c") |
| `VIBE_MH_JOB` | `engine/vk_engine/player_body.cpp` |  | Armed guards at the checkpoints; every person a MetaHuman; the beach's new women (2026-12-09, agent "cast2") |
| `VIBE_MH_OLD_SIZE` | `engine/vk_engine/player_body.cpp` | VIBE_MH_OLD_SIZE=1: MetaHumans drawn at eye / 1.73 of the soldier, as before 2026-12-09 (to compare) | Animation round 5 (2026-12-09, agent "anim5"): shot bodies thrown by their reaction clip, small people, arms in the air, the player's height |
| `VIBE_MH_OUTFIT` | `engine/vk_engine/player_body.cpp` | VIBE_MH_OUTFIT=<k>: every MetaHuman wears outfit k of its identity (0 = the one it was made in) when it has that many | Made garments, round 2: a fitted shirt, a bartender's apron, outfits as their own axis (2026-12-09, agent "cloth2") |
| `VIBE_MOON_GAIN` | `engine/vk_engine/render/lens_fx.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_NAN_SHOW` | `engine/vk_engine/render/bloom.cpp`, `engine/vk_engine/render/frame.cpp` | VIBE_NAN_SHOW=1: a pixel that is not a finite number (NaN, inf) is shown red instead of being dropped - in the lit picture before the TAA (taa.frag) and in t... | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_NAV_DEBUG` | `engine/vk_engine/people/nav_glue.cpp` | VIBE_NAV_DEBUG=1: the navmesh round the player drawn, its paths, cover, obstacles; tile build times in the log | Navigation (2026-12-10; `src/nav`, `vk_engine/people/nav_glue.cpp`) |
| `VIBE_NAV_TOUR` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/people/nav_glue.cpp` | VIBE_TEST_RACE=run/quick/results/wreck/armed: a race at the dirt track run by hooks (places/race_game.cpp); the camera's hold is off with it (and off with VI... | Navigation (2026-12-10; `src/nav`, `vk_engine/people/nav_glue.cpp`) |
| `VIBE_NEON_LIGHT` | `engine/vk_engine/render/lights.cpp` | at 1 the diner's red tube still turned its whole room red at night | World sound and live engines (2026-11-30) |
| `VIBE_NET` | `engine/vk_engine/net/multiplayer.cpp` |  | Multiplayer (LAN) |
| `VIBE_NET_CAR_DELAYED` | `engine/net/net.cpp` | VIBE_NET_CAR_DELAYED=1: remote cars shown in the past, between two states, as before 2026-12-05 (to compare) | Remote cars: where they really are, which car it is, whose sky (2026-12-05) |
| `VIBE_NET_ID` | `engine/net/net.cpp` | VIBE_NET_ID=<n>: this id - tests: of two instances the lower one hosts | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_NET_LAG` | `engine/net/net.cpp` |  | The server module: one world for every player (2026-12-03) |
| `VIBE_NET_LOSS` | `engine/net/net.cpp` |  | The server module: one world for every player (2026-12-03) |
| `VIBE_NET_PLAYER_DELAYED` | `engine/net/net.cpp` | VIBE_NET_PLAYER_DELAYED=1: remote players on foot shown in the past, between two states, as before 2026-12-05 (to compare) | Remote cars: where they really are, which car it is, whose sky (2026-12-05) |
| `VIBE_NET_PORT` | `engine/net/net.cpp` |  | Cars: drawn between physics steps, and on the network (2026-11-23, night) |
| `VIBE_NO_AIRFIELD` | `engine/highway.cpp`, `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/airfield.cpp` +1 | VIBE_NO_AIRFIELD=1: no airfield - no model, people or aircraft (the ground stays), no lights at its mouth | The airfield: a military airbase in the green valley north of the river (2026-11-27) |
| `VIBE_NO_AIRFIELD_CARS` | `engine/vk_engine/jeep.cpp` | VIBE_NO_AIRFIELD_CARS=1: none of them (the airfield shows no vehicles then) | Every vehicle with wheels is drivable (2026-12-05, protocol 40) |
| `VIBE_NO_AIRFIELD_SIGNALS` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/signals.cpp` | VIBE_NO_AIRFIELD_SIGNALS=1: no traffic lights at the airfield's mouth (its turns give way, as before) | Traffic lights at the airfield's mouth (item 20) |
| `VIBE_NO_AMBIENT` | `engine/vk_engine/sound_env.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_ARM_CLEAR` | `engine/vk_engine/player_body.cpp` | a free arm round this body's own trunk, not the soldier's: build_fit.h Trunk - VIBE_NO_ARM_CLEAR=1: without, to compare | Skeleton round (2026-12-08, agent "skel2"): seats, the women's arms, a shoulder, the ragdoll on its own joints, free arms |
| `VIBE_NO_ARM_HANG` | `engine/vk_engine/player_body.cpp` | VIBE_NO_ARM_HANG=1: a free hanging arm stays where the arm clearance and the limb guard pushed it (as before 2026-12-10, to compare) | The weapon holds, round 2: the gun comes to the arms, straight wrists, a lowered weapon (2026-12-10, agent "guns2") |
| `VIBE_NO_BANK_STRIP` | `engine/vk_engine/water/water_wet.cpp` | water_bed.glsl: the bank's shingle / gravel / mud strip | Shores: bank strip, shore kit, calm margins; shaded grass; the stream's seam (2026-11-26, night 2) |
| `VIBE_NO_BEACH` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/beach.cpp`, `engine/vk_engine/player/animlab.cpp` | The beach's people (tools/beach/make_beach.py writes its nav; npc/beach_day.h: who is there at which hour). VIBE_NO_BEACH=1: none. | Second pass (2026-12-06, evening): cars, lying down, music, the night, detail |
| `VIBE_NO_BEACH_CARS` | `engine/vk_engine/npc_world.cpp` | VIBE_NO_BEACH_CARS=1: no cars for the beach's guests - everybody comes and goes on foot along the quarter's street | Second pass (2026-12-06, evening): cars, lying down, music, the night, detail |
| `VIBE_NO_BEACH_DANCE` | `engine/vk_engine/npc_world.cpp` | the beach bar's dancers and its DJ stand still | Third pass (2026-12-06, night): the bar's evening - music, lights, a crowd |
| `VIBE_NO_BEACH_MUSIC` | `engine/vk_engine/places/beach_music.cpp` | the bar's music is silent (the beat, the lights and the dancers go on) | Second pass (2026-12-06, evening): cars, lying down, music, the night, detail |
| `VIBE_NO_BEACH_SHOW` | `engine/vk_engine/places/beach.cpp` | the beach bar's rig is dark: no show lights, beams, flames | Third pass (2026-12-06, night): the bar's evening - music, lights, a crowd |
| `VIBE_NO_BED_RELIEF` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_BED_SCAN` | `engine/vk_engine/water/water_wet.cpp` | the bed from the scanned sets: shaders/water_bed.glsl | White water as lace, the stream's banks, the bed from scanned sets (2026-11-26, late) |
| `VIBE_NO_BED_TINT` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_BLAST_DIRT` | `engine/vk_engine/terrain/blast_dirt.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_BODY_RT` | `engine/vk_engine/render/body_rt.cpp` |  | People: the plate at the neck, flickering skin, lying down (2026-12-06, night) |
| `VIBE_NO_BODY_SHADOW` | `engine/vk_engine/render/clutter_shadow.cpp` |  | MetaHuman people, stage 3c: the close-up flaws of the cast (2026-12-08, agent "mh6c") |
| `VIBE_NO_BODY_STOP` | `engine/vk_engine/car_hits.cpp` |  | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_NO_BREAK` | `engine/vk_engine/places/roadside_break.cpp`, `engine/vk_engine/places/race_track.cpp` | VIBE_NO_BREAK=1: the track's boards, bales and posts merged and solid as before | The race track's tyre walls: loose tyres (2026-12-05, protocol 38) |
| `VIBE_NO_BRIDGES` | `engine/highway.cpp` |  | Round of 2026-11-22, evening: car park, bridge, lights, screens, quality levels |
| `VIBE_NO_BUS_BAY` | `engine/highway.cpp` |  | Highways: roads from a line (2026-11-22) |
| `VIBE_NO_CALM_MARGIN` | `engine/vk_engine/water/water_wet.cpp` | terrain_rm_main_water.glsl: flow and ripples calm toward the bank | Shores: bank strip, shore kit, calm margins; shaded grass; the stream's seam (2026-11-26, night 2) |
| `VIBE_NO_CALM_TALK` | `engine/talk_calm.h` | VIBE_NO_CALM_TALK=1: talk as before 2026-12-08 (the old gestures, turns, talkers' clips - to compare) | Calm talk (2026-12-08, agent "calm") |
| `VIBE_NO_CARRY` | `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_NO_CAR_COLLIDE` | `engine/vk_engine/jeep.cpp` |  | Cars strike cars; traffic that follows and overtakes; the military police (2026-11-25, night) |
| `VIBE_NO_CAR_DAMAGE` | `engine/vk_engine/car_damage.cpp`, `engine/vk_engine/car_shot.cpp` |  | Cars: off-road springs, grip by the ground; damage - scratches, pieces that come off, dents (2026-11-27) |
| `VIBE_NO_CAR_DOORS` | `engine/vk_engine/jeep.cpp` | the jeep is open-sided | Nobody walks through anything; car doors (2026-11-26) |
| `VIBE_NO_CAR_GLASS` | `engine/vk_engine/jeep.cpp` |  |  |
| `VIBE_NO_CAR_HITS` | `engine/vk_engine/car_hits.cpp` |  | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_NO_CAR_PIECES` | `engine/vk_engine/jeep.cpp` |  | Cars: off-road springs, grip by the ground; damage - scratches, pieces that come off, dents (2026-11-27) |
| `VIBE_NO_CAR_PIN` | `engine/vk_engine/people/ragdoll.cpp` | the seat belt: once, the moment it falls; VIBE_NO_CAR_PIN=1 leaves it loose in the cabin | Ragdolls (`vk_engine/people/ragdoll.cpp`, `PhysicsWorld::add_ragdoll`) |
| `VIBE_NO_CAR_SOUND` | `engine/vk_engine/jeep.cpp` |  | Car sound (2026-11-25) |
| `VIBE_NO_CHR_OCCL` | `engine/vk_engine/render/chr_occl.cpp`, `engine/vk_engine/render/mesh_part_cull.cpp` | VIBE_NO_CHR_OCCL=1: as before (only what stands still is tested). | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_CLEAN_SEAMS` | `engine/vk_engine/jeep.cpp` | and the hole it leaves - has a straight edge. VIBE_NO_CLEAN_SEAMS=1: the triangles as they are) | The cage car, fifth round: seams, dents from the physics, tripping, smoke (2026-11-27) |
| `VIBE_NO_CLIFF_FORMATIONS` | `engine/vk_engine/nature/rock_formations.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_CLIFF_WALLS` | `engine/vk_engine/nature/rock_formations_gpu.cpp`, `engine/vk_engine/nature/rock_bake.cpp`, `engine/vk_engine/nature/rock_cliffs.cpp` +1 |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_CLUSTERS` | `engine/vk_engine/nature/vegetation.cpp`, `engine/vk_engine/render/cluster_draw.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_CLUSTER_OCCL` | `engine/vk_engine/render/cluster_draw.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_CLUTTER_SHADOW` | `engine/vk_engine/render/clutter_shadow.cpp` | A/B test hook |  |
| `VIBE_NO_COMMUTE` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/player/animlab.cpp` |  | The commuters: cars that drive to the tower, park, and go in (2026-12-01) |
| `VIBE_NO_CRAG_BANDS` | `engine/vk_engine/nature/rock_formations.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_CRASHFX` | `engine/vk_engine/car_crashfx.cpp` | no scrape sparks, no engine fires (the damage's glass and wheels stay) | Crash spectacle: wheels off, glass, sparks, engine fires (2026-12-05) |
| `VIBE_NO_CRASH_SOUND` | `engine/vk_engine/car_damage.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_CROSSINGS` | `engine/vk_engine/places/crossings.cpp` | VIBE_NO_CROSSINGS=1: no crossing is controlled - nobody waits at a kerb, no car is held for a walker | Kestrel Court's traffic, lights and crossings (2026-12-10, agent "cross") |
| `VIBE_NO_CROWD` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/player/animlab.cpp` | there while a player is near (npc.cpp "THE ADDED SITES"). VIBE_NO_CROWD=1: without them. | People in the pavilion and on the launch pad; the walk that read as the walking dead (2026-11-26) |
| `VIBE_NO_CURTAIN` | `engine/vk_engine/water/water_spray.cpp` |  |  |
| `VIBE_NO_DANCE_CLIPS` | `engine/vk_engine/npc_world.cpp` | the bar's people as before: the procedural dance, the talking hand | Fourth pass (2026-12-07): dance clips on the beat, groups that talk |
| `VIBE_NO_DEATH_CLIPS` | `engine/vk_engine/npc_world.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_NO_DECK_CUT` | `engine/vk_engine/nature/veg_stream.cpp` | VIBE_NO_DECK_CUT=1: grass grows through boardwalks and decks again (the footprints are not cut out of the near ground's bake: a before / after picture) | No grass on a boardwalk: ground cover footprints (2026-12-06, late) |
| `VIBE_NO_DIRT_MOUTH` | `engine/highway.cpp` | ... and the race track's access road where it leaves its road (kDirtMouth, as the quarry's; VIBE_NO_DIRT_MOUTH=1: none). | Roads: low lamps, the roadside, the dirt road and its mouth (2026-12-03) |
| `VIBE_NO_DOORS` | `engine/vk_engine/places/doors.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_NO_EARLY_SHADERS` | `engine/vk_engine.cpp` | VIBE_NO_EARLY_SHADERS=1: as before. | The first-ever start, second round: 64 s -> 52 s (2026-12-04) |
| `VIBE_NO_ENTRY` | `engine/vk_engine/car_entry.cpp` |  | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_NO_FACE_SHAPES` | `engine/vk_engine/people/face_morph.cpp` | VIBE_NO_FACE_SHAPES=1: no face shapes (the bones and the shader's pushes, as before 2026-12-07) | People who look like people; what people carry (2026-11-27) |
| `VIBE_NO_FAR_CRATERS` | `engine/vk_engine/terrain/craters.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_FFT` | `engine/vk_engine/water/water_sim.cpp`, `engine/vk_engine/water/water_fx.cpp` |  | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_NO_FIELD_TINT` | `engine/vk_engine/core/descriptors.cpp` | placement puts the meadow (plant_gpu.cpp: home's chart only). VIBE_NO_FIELD_TINT=1: none. | Levels of detail and shader builds |
| `VIBE_NO_FINGER_WRAP` | `engine/vk_engine/player_body.cpp` | VIBE_NO_FINGER_WRAP=1: the support fingers as the animator closed them on the canonical skeleton, not again on the body's own fingers (as before 2026-12-10, ... | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_NO_FLASH_SHADOWMAP` | `engine/vk_engine/core/descriptors.cpp` | A/B test hook |  |
| `VIBE_NO_FLYOVER_ABUTMENTS` | `engine/vk_engine/places/bridges.cpp` | VIBE_NO_FLYOVER_ABUTMENTS=1: no concrete block under a flyover's foot (the bare end of the ramp's shelf, to compare) | Terrain leftovers: the flyover's foot, the deck's ends, a sign's far card (2026-12-12, agent "terr3", second round) |
| `VIBE_NO_FOAM_DRIFT` | `engine/vk_engine/water/water_solver.cpp` | the long-lived drift foam: water_solver.comp z | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_NO_FOAM_LIFT` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_FOAM_PARTICLES` | `engine/vk_engine/water/water_solver.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_NO_FOG_HISTORY` | `engine/vk_engine/render/atmosphere.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_NO_FOG_LIGHTS` | `engine/vk_engine/render/atmosphere.cpp` | VIBE_NO_FOG_LIGHTS=1: the same as VIBE_FOG_LIGHTS=0 - no lamps, beams or flashes in the air | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_NO_FOOT_GROUND` | `engine/vk_engine/npc_world.cpp` |  | People a hand above the ground (2026-12-04) |
| `VIBE_NO_FOOT_RELIEF` | `engine/vk_engine/npc_world.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_NO_FP_BODY` | `engine/vk_engine/player_body.cpp` | VIBE_NO_FP_BODY=1: the player's own view draws the body everybody sees, not the one with the sleeves' ends pulled back (mh_<who>_body_fp_lod0) | People's kit leftovers: a police cap, pilots, women workers, the service pistol, the hero's wrist (2026-12-10, agent "kit") |
| `VIBE_NO_FP_CONVERGE` | `engine/vk_engine/player_body.cpp` | VIBE_NO_FP_CONVERGE=1: the weapon in the player's own view is held parallel to the view (as before 2026-12-10), its bore not through the crosshair's point | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_NO_FX_FOG` | `engine/vk_engine/render/post_fx.cpp` | VIBE_NO_FX_FOG=1: off for this run without touching the saved setting | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_NO_GARDEN` | `engine/vk_engine/places/garden_world.cpp`, `engine/vk_engine/player/animlab.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_GATES` | `engine/vk_engine/places/gates.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_GATE_ROAD` | `engine/highway.cpp` |  | Road joins, third look (2026-12-04) |
| `VIBE_NO_GORE_PAVING` | `engine/vk_engine/places/bridges.cpp` |  | Junctions, measured: every mouth by rule, the tower's T, gores, pavements (2026-12-11, agent "junctions") |
| `VIBE_NO_GPU_DECALS` | `engine/vk_engine/render/gpu_decals.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_NO_GPU_MAP` | `engine/vk_engine/core/mem_log.cpp` | VIBE_NO_GPU_MAP=1: no table of what is where in video memory (the device-fault dump then names nothing) | The second machine (AMD): revalidation and the checklist (2026-12-04) |
| `VIBE_NO_GPU_PARTICLES` | `engine/gpu_particles.cpp`, `engine/vk_engine/gpu_particles_gpu.cpp` |  | GPU particles (2026-12-01) |
| `VIBE_NO_GRASS_SHADOW` | `engine/vk_engine/render/clutter_shadow.cpp` | VIBE_NO_GRASS_SHADOW=1: none; VIBE_GRASS_SHADOW=1: the long tufts only, 2: the near map only. | Levels of detail and shader builds |
| `VIBE_NO_GRASS_TRAIL` | `engine/vk_engine/terrain/grass_trail.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_GROUND_DEBRIS` | `engine/vk_engine/core/settings.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_NO_GROUND_DECALS` | `engine/vk_engine/core/settings.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_NO_GROUND_DETAIL` | `engine/vk_engine/render/ssdm.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_GROUND_LAYERS` | `engine/vk_engine/core/descriptors.cpp` | VIBE_NO_GROUND_LAYERS=1: no rock / scree / turf scans, no grain over the baked ground. Not "as before": the loose stones keep their new shapes (terrain_rm_ma... | The ground close up: material layers (2026-12-09, agent "ground2") |
| `VIBE_NO_GROUND_LSD` | `engine/vk_engine/core/settings.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_NO_GROUND_PASTE` | `engine/vk_engine/core/settings.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_NO_GROUND_RELIEF` | `engine/vk_engine/core/descriptors.cpp`, `engine/vk_engine/nature/plant_gpu.cpp` | VIBE_NO_GROUND_RELIEF=1: no hummocks, worn earth, dried mud, mole hills, burrows or outcrops on the open ground (terrain_rm_ground_relief.glsl) | The open ground close up: hummocks, cracks, holes, outcrops (2026-12-12, agent "ground") |
| `VIBE_NO_GROUND_VT` | `engine/vk_engine/terrain/terrain_bake.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_GUARD_EASE` | `engine/vk_engine/people/limb_guard.cpp` | VIBE_NO_GUARD_EASE=1: the limb guard's correction as each frame's pose gives it, not eased in time (as before 2026-12-09, to compare) | Animation round 3 (2026-12-09, agent "anim3"): an arm that snapped under a table, shot people "flying", the player in a talk |
| `VIBE_NO_HAND_HOLD` | `engine/vk_engine/player_body.cpp` | VIBE_NO_HAND_HOLD=1: the joint limits may take a held hand off its grip (as 2026-12-08, to compare) | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_NO_HEATH` | `engine/heath.h` | VIBE_NO_HEATH=1: no heath - no plume grass, heather or tussocks, the turf and the ground as before (A/B, timings) | The heath: red and purple grassland by the dirt tracks (2026-12-06) |
| `VIBE_NO_HEAT_SHIMMER` | `engine/vk_engine/render/lens_fx.cpp` | VIBE_NO_HEAT_SHIMMER=1: no shimmer at all (no sources, no hot road). | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_NO_HEIGHT_SPLIT` | `engine/vk_engine/places/world_textures.cpp` | VIBE_NO_HEIGHT_SPLIT=1: the normal maps keep their height in the alpha (one RGBA8 / BC7 map, as before 2026-12-05) | Video memory and RAM, and loading stalls (2026-12-05) |
| `VIBE_NO_HILL_PULLOUT` | `engine/highway.cpp` | VIBE_NO_HILL_PULLOUT=1: the hill track without its pull-out; its cars then stand nowhere special | The hill track: a dirt track carved into the slope (2026-12-04) |
| `VIBE_NO_HILL_TRACK` | `engine/highway.cpp`, `engine/vk_engine/jeep.cpp` | VIBE_NO_HILL_TRACK=1: no hill track - its ground, bridge, pull-out and cars - as before 2026-12-04 | Remote cars: where they really are, which car it is, whose sky (2026-12-05) |
| `VIBE_NO_HIT_ALBEDO` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_NO_HIZ` | `engine/vk_engine/nature/vegetation.cpp`, `engine/vk_engine/terrain/terrain_patches.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_HOLES` | `engine/vk_engine/people/security_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_HOME_DRESS` | `engine/vk_engine/npc_world.cpp` | VIBE_NO_HOME_DRESS=1: beach guests keep their beachwear everywhere (as before 2026-12-11) | The dress rules: who is seen where in what; the cast's self-check (2026-12-10, agent "castfix") |
| `VIBE_NO_HOME_ROCK_TOPS` | `engine/vk_engine/nature/rock_formations_gpu.cpp` | grows on a boulder or on a clint), one texel wider than they are. VIBE_NO_HOME_ROCK_TOPS=1: as before. | World sound and live engines (2026-11-30) |
| `VIBE_NO_HOSPITAL` | `engine/highway.cpp`, `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/rocket.cpp` | nearest the gate in the middle of the hospital plot's east edge. VIBE_NO_HOSPITAL=1: none. | The hospital and the ambulances (2026-12-01) |
| `VIBE_NO_HOUSE_PATH` | `engine/vk_engine/places/rocket.cpp` |  | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_NO_INTERCHANGE` | `engine/highway.cpp` |  | The south highway and its interchange (2026-11-30) |
| `VIBE_NO_JET_ROAR` | `engine/vk_engine/vehicles/pilot.cpp`, `engine/vk_engine/vehicles/spacejets.cpp` | and its share of the recordings' roar, followed. VIBE_NO_JET_ROAR=1: the engine alone, as before. | World sound and live engines (2026-11-30) |
| `VIBE_NO_JET_SHADOWS` | `engine/vk_engine/places/airfield.cpp` |  | The aircraft: exhaust and afterburner, wheels and struts, shadows (2026-11-27, night) |
| `VIBE_NO_JOINT_LIMITS` | `engine/vk_engine/player_body.cpp` | VIBE_NO_JOINT_LIMITS=1: the drawn pose is not clamped into the human joint ranges (to compare) | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_NO_JOIN_FIT` | `engine/vk_engine/places/join_shots.cpp` | VIBE_NO_JOIN_FIT=1: a model's paving lies on the road as its script laid it (the lip, to compare) | Road joins, fifth look: measured (2026-12-04) |
| `VIBE_NO_JUNCTION` | `engine/highway.cpp` |  | The castle lane: one lane of asphalt along the river, its bridge, rocks and car park (2026-11-25) |
| `VIBE_NO_KEEP_CLEAR` | `engine/vk_engine/places/signals.cpp` | VIBE_NO_KEEP_CLEAR=1: the public road's ways enter the box whatever stands beyond it | Kestrel Court's traffic after the third round: far poles, refuges, open aisles, squared bays (2026-12-10, agent "cross2") |
| `VIBE_NO_LADDER` | `npc/commute.cpp`, `npc/npc_traffic.cpp` | VIBE_NO_LADDER=1: the jam ladder off (turn / back up / park and walk by patience) - for a count without it | The jam ladder: nobody waits for ever at a hole (2026-12-05) |
| `VIBE_NO_LAFAN` | `engine/vk_engine/player/lafan_prep.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_NO_LAFAN_FETCH` | `engine/vk_engine/player/lafan_prep.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_NO_LAMP_GLINT` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_LAMP_SHADOWMAP` | `engine/vk_engine/core/descriptors.cpp` | A/B test hook |  |
| `VIBE_NO_LAMP_STREAK` | `engine/vk_engine/car_lamps.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_LANDMARKS` | `engine/vk_engine/places/landmarks.cpp`, `engine/vk_engine/player/animlab.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_LANE` | `engine/highway.cpp` |  | The castle lane: one lane of asphalt along the river, its bridge, rocks and car park (2026-11-25) |
| `VIBE_NO_LANE_FORMATIONS` | `engine/vk_engine/nature/rock_formations.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_LANE_ROCKS` | `engine/vk_engine/places/lane_edge.cpp` |  | The castle lane: one lane of asphalt along the river, its bridge, rocks and car park (2026-11-25) |
| `VIBE_NO_LAUNCH_MOUTH` | `engine/highway.cpp` | VIBE_NO_LAUNCH_MOUTH=1: none (as before). | Road joins, second look (2026-12-04) |
| `VIBE_NO_LAYOUT_CHECK` | `engine/vk_engine/core/descriptors.cpp` |  | The second machine (AMD): revalidation and the checklist (2026-12-04) |
| `VIBE_NO_LEAN_CLIP` | `engine/vk_engine/car_entry.cpp` |  |  |
| `VIBE_NO_LIE_RELIEF` | `engine/vk_engine/people/ragdoll.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_NO_LIGHT_REUSE` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_NO_LIGHT_TREE` | `engine/vk_engine/render/lights.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_NO_LIMB_GUARD` | `engine/vk_engine/people/limb_guard.cpp`, `engine/vk_engine/player_body.cpp` | VIBE_NO_LIMB_GUARD=1: limbs as the animation has them (to compare) | Shoulders, and no limb inside a body or what it touches (2026-12-07, agent "limbs") |
| `VIBE_NO_LIMP_TOPPLE` | `engine/vk_engine/people/ragdoll.cpp` |  | Animation round 4 (2026-12-09, agent "anim4"): into and out of a high cab, a shot body that ended squatting |
| `VIBE_NO_LIVE_ENGINE` | `engine/world_sound.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_LOD_FADE` | `engine/vk_engine/render/mesh_part_cull.cpp` | Batched parts only, and only with the pre-pass's dither shader. VIBE_NO_LOD_FADE=1: none. | World sound and live engines (2026-11-30) |
| `VIBE_NO_LOW_PRIORITY` | `engine/jobs.cpp` | VIBE_NO_LOW_PRIORITY=1: the loaders at normal priority, as before 2026-12-01 - to compare | World sound and live engines (2026-11-30) |
| `VIBE_NO_MALL_BUS` | `engine/vk_engine/npc_world.cpp` | VIBE_NO_MALL_BUS=1: the bus does not stop at the shopping centre (three places, as before) | Kestrel Court's traffic, lights and crossings (2026-12-10, agent "cross") |
| `VIBE_NO_MALL_SIGNALS` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/signals.cpp` | VIBE_NO_MALL_SIGNALS=1: no lights at the shopping centre's junctions (its turns out give way). | Kestrel Court's traffic, lights and crossings (2026-12-10, agent "cross") |
| `VIBE_NO_MALL_TRAFFIC` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/residential.cpp` | VIBE_NO_MALL_TRAFFIC=1: nobody drives to the shopping centre (its roads and car park as before: empty of traffic). | Kestrel Court's traffic, lights and crossings (2026-12-10, agent "cross") |
| `VIBE_NO_MBRICKS` | `engine/vk_engine/player/mbricks_player.cpp` | VIBE_NO_MBRICKS=1: the player's body on motion matching alone (no MotionBricks, the model never loaded) | `src/engine/vk_engine/` by topic |
| `VIBE_NO_MEADOW` | `engine/vk_engine/core/descriptors.cpp`, `engine/vk_engine/nature/plant_gpu.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_MEDIC` | `engine/vk_engine/people/medic_world.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_NO_MESH_CACHE` | `game/level.cpp` |  | Start-up: the timeline and what was done about it (2026-12-04) |
| `VIBE_NO_MESH_LOD` | `engine/vk_engine/places/castle_mesh.cpp`, `engine/vk_engine/places/highway_furniture.cpp`, `engine/vk_engine/render/mesh_part_cull.cpp` +4 | VIBE_NO_MESH_LOD=1: none; VIBE_LOG_MESH_LOD=1: every 2 s, the parts and triangles by level. | World sound and live engines (2026-11-30) |
| `VIBE_NO_MINE_STOP` | `engine/highway.cpp` |  | Highways: roads from a line (2026-11-22) |
| `VIBE_NO_MINIGAMES` | `engine/vk_engine/places/race_game.cpp`, `engine/vk_engine/player/animlab.cpp` | VIBE_NO_MINIGAMES=1: no start circle, no pit, no race (the track as before 2026-12-06) | Mini games: the start circle, and the dirt track's race with its pit and crew (2026-12-06) |
| `VIBE_NO_MORE_JEEPS` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/player/animlab.cpp` | VIBE_NO_MORE_JEEPS=1: no third players' jeep (the SUVs shown as jeeps stay) | Remote cars: where they really are, which car it is, whose sky (2026-12-05) |
| `VIBE_NO_NAV` | `engine/vk_engine/people/nav_glue.cpp` | VIBE_NO_NAV=1: no navmesh (the fight on nav_simple, the people on their graphs) | Navigation (2026-12-10; `src/nav`, `vk_engine/people/nav_glue.cpp`) |
| `VIBE_NO_NET` | `engine/vk_engine/net/multiplayer.cpp`, `engine/vk_engine/player/animlab.cpp` |  | Multiplayer (LAN) |
| `VIBE_NO_NPC` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/player/animlab.cpp` |  | People and cars that live their own life: the NPC engine (2026-11-24) |
| `VIBE_NO_OBJECTS` | `engine/vk_engine/places/objects.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_PAINT` | `engine/vk_engine/places/signals.cpp`, `engine/vk_engine/render/paint.cpp`, `engine/vk_engine/places/bridges.cpp` +1 | other decks' and sheets' lines are made. With VIBE_NO_PAINT=1, or without the file, the ramps keep their mesh lines. | Painted markings (2026-12-11) |
| `VIBE_NO_PARTICLE_COLLIDE` | `engine/vk_engine/gpu_particles_gpu.cpp` |  | GPU particles (2026-12-01) |
| `VIBE_NO_PARTICLE_HALF` | `engine/vk_engine/gpu_particles_gpu.cpp` |  | GPU particles (2026-12-01) |
| `VIBE_NO_PART_BATCH` | `engine/vk_engine/places/castle_mesh.cpp`, `engine/vk_engine/render/mesh_part_cull.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PART_CULL` | `engine/vk_engine/render/mesh_part_cull.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PART_FARCUT` | `engine/vk_engine/render/mesh_part_cull.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PART_IMPOSTORS` | `engine/vk_engine/render/part_impostor.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PART_LOD` | `engine/vk_engine/render/mesh_part_cull.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PART_OCCL` | `engine/vk_engine/render/mesh_part_cull.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PATCH_OCCL` | `engine/vk_engine/terrain/terrain_patches.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PATCH_PREFETCH` | `engine/vk_engine/jeep.cpp` | VIBE_NO_PATCH_PREFETCH=1: the first patch of a car is only made when it is taken (to compare) | Video memory and RAM, and loading stalls (2026-12-05) |
| `VIBE_NO_PATH_FLOOR` | `npc/npc_people.cpp` | as before 2026-12-10, to compare | A walker's height on a navmesh path (2026-12-10, agent "sink": "NPCs sometimes walk inside the ground ... like 30 cm, then suddenly it's correct") |
| `VIBE_NO_PEOPLE_CAPS` | `engine/vk_engine/people/people_caps.cpp` | VIBE_NO_PEOPLE_CAPS=1: no capsules - people's shade as before 2026-12-07 (to compare) | People's light: patches, contact shade, clothes through limbs (2026-12-07, agent "plight") |
| `VIBE_NO_PEOPLE_FIRST` | `npc/manoeuvre.cpp` | 1: off for all; 2: off for all but the commuters - a count of strikes without the rule | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_NO_PIPELINE_CACHE` | `engine/vk_engine/core/pipelines_setup.cpp`, `engine/vk_engine/loader_screen.cpp` |  | First start: shaders compile while you play |
| `VIBE_NO_PIT_LANE` | `engine/highway.cpp` | VIBE_NO_PIT_LANE=1: the race track's pit lane is not laid as dirt (the pit stands as before 2026-12-07's ground) | The ground as drawn, the race track's pit lane, the spotters' terrace (2026-12-07, agent "ground") |
| `VIBE_NO_PLACE` | `engine/place_package.cpp`, `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/crossings.cpp` +1 | VIBE_NO_PLACE=<id>[,<id>..]: those place packages are not there at all - no ground shape, no model, no road (`all`: none) | In the engine |
| `VIBE_NO_PLACE_PACKAGES` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/crossings.cpp`, `engine/vk_engine/places/place_packages.cpp` +4 | VIBE_NO_PLACE_PACKAGES=1: no place package's model or sidecar is placed (their outlines and ground are in the level file all the same) | The plane spotters' viewpoint (item 18) |
| `VIBE_NO_PLACE_STREAM` | `engine/vk_engine/places/castle_mesh.cpp` |  | Places stream (2026-12-04, second round of the start-up work) |
| `VIBE_NO_PLAN` | `npc/commute.cpp`, `npc/medic.cpp`, `npc/npc_impl.h` |  | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_NO_PLANT_GPU` | `engine/vk_engine/nature/plant_gpu.cpp`, `engine/vk_engine/nature/veg_zones.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_PLANT_LOD` | `engine/scatter.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_PLANT_OCCL` | `engine/vk_engine/nature/plant_gpu.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_PLAN_TURN` | `npc/npc_traffic.cpp` | the drill for traffic and police only; commuters still plan | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_NO_POS_FETCH` | `engine/vk_engine/core/setup.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_NO_POWER` | `engine/highway.cpp`, `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/gates.cpp` +1 | VIBE_NO_POWER=1: no power station, no road to it, no power lines (the terrace stays) | The power station and the power lines (2026-12-06) |
| `VIBE_NO_POWER_STEAM` | `engine/vk_engine/places/power_station.cpp` | VIBE_NO_POWER_STEAM=1: no steam over the power station's cooling towers | The power station and the power lines (2026-12-06) |
| `VIBE_NO_POWER_WIRES` | `engine/vk_engine/places/power_lines.cpp` | VIBE_NO_POWER_WIRES=1: the power lines' wires are not drawn (what they cost: a before / after) | The power station and the power lines (2026-12-06) |
| `VIBE_NO_PUDDLE_HOLLOWS` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_QUARRY` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/quarry.cpp`, `engine/vk_engine/player/animlab.cpp` |  | The sandstone quarry and its lorries (2026-12-01) |
| `VIBE_NO_QUARRY_ROAD` | `engine/highway.cpp` |  | The sandstone quarry and its lorries (2026-12-01) |
| `VIBE_NO_RAG_RAISE` | `engine/vk_engine/people/ragdoll.cpp` | up while it falls: nothing jumps. VIBE_NO_RAG_RAISE=1: as before. | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_NO_RAMP_TAPER` | `engine/vk_engine/places/bridges.cpp` | VIBE_NO_RAMP_TAPER=1: a slip lane's sheet begins and ends square at full width, as before 2026-12-12 (a before / after picture) | Exits and junctions: the standard, an inventory, what the bake now refuses (2026-12-12, agent "exits") |
| `VIBE_NO_RAMP_WALLS` | `engine/vk_engine/places/bridges.cpp` | VIBE_NO_RAMP_WALLS=1: no retaining walls along the interchange's ramps (the bank the ground draws, to compare) | Visual tour fixes, third look: retaining walls at the interchange, the snow's flecks (2026-12-11, agent "terr3") |
| `VIBE_NO_RAPID_LEDGES` | `engine/vk_engine/nature/rock_formations.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_NO_REASSESS` | `npc/commute.cpp` | VIBE_NO_REASSESS=1: a plan is driven as it was made, and asked standing - for a count without | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_NO_RECOIL` | `engine/vk_engine/player/combat.cpp` |  | Weapons, deaths, aircraft, the rocket on the network (2026-11-27) |
| `VIBE_NO_REFL_CAUSTICS` | `engine/vk_engine/water/water_sim.cpp` |  | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_NO_REGIONS` | `engine/vk_engine/terrain/regions.cpp` |  | 5. Authoring |
| `VIBE_NO_REROUTE` | `npc/commute.cpp` | VIBE_NO_REROUTE=1: commuters in a long queue never look for another route (the behaviour before 2026-12-09) |  |
| `VIBE_NO_RETRO` | `engine/vk_engine/places/highway_furniture.cpp` |  | Highways: roads from a line (2026-11-22) |
| `VIBE_NO_RIPPLE_FIELD` | `engine/vk_engine/water/water_sim.cpp` |  | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_NO_RIVER_BIG_ROCKS` | `engine/vk_engine/nature/rock_bake.cpp`, `engine/vk_engine/nature/rock_formations.cpp`, `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_NO_RIVER_BOULDERS` | `engine/vk_engine/nature/rock_formations.cpp` |  |  |
| `VIBE_NO_RIVER_PLANTS` | `engine/scatter.cpp`, `engine/vk_engine/water/river_stream.cpp` |  | The lane's dry-stone wall and the river's plants (2026-11-25, late) |
| `VIBE_NO_ROAD_END` | `engine/highway.cpp` | and the slab dives under it there (road_joins fit_mesh). VIBE_NO_ROAD_END=1: none. | The castle lane: one lane of asphalt along the river, its bridge, rocks and car park (2026-11-25) |
| `VIBE_NO_ROAD_MESH` | `engine/vk_engine/water/water_wet.cpp` | cube.frag ASPHALT ON A MESH, road_mesh.glsl: material 16 - 2026-12-04 | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_NO_ROAD_SOUND` | `engine/vk_engine/jeep.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_ROAD_WALKS` | `engine/vk_engine/places/bridges.cpp`, `engine/vk_engine/places/signals.cpp` | no pavements laid: no dropped kerbs, no crossing | Junctions, measured: every mouth by rule, the tower's T, gores, pavements (2026-12-11, agent "junctions") |
| `VIBE_NO_ROCK_ACCUM` | `engine/vk_engine/nature/rock_bake.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_ROCK_BAKE` | `engine/vk_engine/nature/rock_bake.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_ROCK_BAKE_FILE` | `engine/vk_engine/nature/rock_bake.cpp` |  |  |
| `VIBE_NO_ROCK_BREAKER` | `engine/vk_engine/nature/rock_bake.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_ROCK_FORMATIONS` | `engine/vk_engine/nature/rock_formations_gpu.cpp`, `engine/vk_engine/player/animlab.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_ROCK_TOPS` | `engine/vk_engine/nature/rock_bake.cpp`, `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_ROCK_TOP_GRASS` | `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_RT_FAR_MASK` | `engine/vk_engine/render/rt.cpp` | instances for the bounce and reflection rays to walk). VIBE_NO_RT_FAR_MASK=1: off. | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_NO_RUNNERS` | `engine/vk_engine/npc_world.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_NO_SANDSTONE` | `engine/vk_engine/nature/rock_bake.cpp`, `engine/vk_engine/nature/rock_formations_gpu.cpp`, `engine/vk_engine/nature/rock_sandstone.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_SANDSTONE_GROUND` | `engine/vk_engine/terrain/terrain_textures.cpp`, `engine/world_props.cpp` | asked once: the question to the environment was in every try | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_SCATTER_OCCL` | `engine/vk_engine/render/world_render.cpp` |  |  |
| `VIBE_NO_SCREE` | `engine/vk_engine/nature/scree_stream.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_SEAT_RULE` | `engine/vk_engine/player_body.cpp` | VIBE_NO_SEAT_RULE=1: a seated build keeps its own hip height and the drawn scale about the model's origin (as before 2026-12-08, to compare) | Skeleton round (2026-12-08, agent "skel2"): seats, the women's arms, a shoulder, the ragdoll on its own joints, free arms |
| `VIBE_NO_SEAWEED` | `engine/vk_engine/nature/plant_gpu.cpp` |  | The sea's shore and life: seaweed, the tidal zone, the strand line, gulls, fish (2026-12-01) |
| `VIBE_NO_SEA_BREEZE` | `engine/vk_engine/render/environment.cpp` | VIBE_NO_SEA_BREEZE=1: the sea takes the local wind as before. | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_NO_SEA_CLIFF` | `engine/vk_engine/nature/rock_formations.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_SEA_GRID` | `engine/vk_engine/water/water_grid.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_SEA_LIFE` | `engine/vk_engine/nature/plant_gpu.cpp`, `engine/vk_engine/render/frame.cpp` | w -2: no suspended sediment - compose.frag | The sea's shore and life: seaweed, the tidal zone, the strand line, gulls, fish (2026-12-01) |
| `VIBE_NO_SEA_ROCKS` | `engine/vk_engine/nature/rock_bake.cpp`, `engine/vk_engine/nature/rock_formations.cpp`, `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_NO_SEA_SOLVER` | `engine/vk_engine/water/water_solver.cpp` | w: the solver runs on the sea by the shore too - water_solver.comp THE SEA BY THE SHORE; VIBE_NO_SEA_SOLVER=1: off |  |
| `VIBE_NO_SEA_SWASH` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_SECURITY` | `engine/vk_engine/people/security_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_SETTINGS_RELOAD` | `engine/vk_engine/core/settings.cpp` |  | Build speed (2026-12-03, second round) |
| `VIBE_NO_SHADOW_CUT` | `engine/vk_engine/render/clutter_shadow.cpp`, `engine/vk_engine/render/sun_shadow.cpp` | distance the size rule applies, .w = -1 / -2 (64 m / near map). VIBE_NO_SHADOW_CUT=1: off. | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_NO_SHADOW_OCCL` | `engine/vk_engine/render/mesh_part_cull.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_SHARKS` | `engine/vk_engine/people/sharks.cpp`, `engine/vk_engine/player/animlab.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_SHELTER_MAP` | `engine/vk_engine/places/weather_shelter.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_NO_SHOP_GOODS` | `engine/vk_engine/places/shop_goods.cpp` |  | The mart's goods (2026-11-27) |
| `VIBE_NO_SHORESIDE` | `engine/vk_engine/npc_world.cpp`, `engine/highway.cpp` | talking, walking the pavements - there only while a player is near, as every added site's. VIBE_NO_SHORESIDE=1: none. | World sound and live engines (2026-11-30) |
| `VIBE_NO_SHORE_COMMUTE` | `engine/vk_engine/npc_world.cpp` | its main road at the crossroads (a left turn across the southbound lane - its protected turn: signals.cpp). Home is the road's end at the quarter's gate. VIB... | Kestrel Court's traffic, lights and crossings (2026-12-10, agent "cross") |
| `VIBE_NO_SHORE_DETAIL` | `engine/vk_engine/nature/plant_gpu.cpp`, `engine/vk_engine/water/water_wet.cpp` | shore_tidal.glsl: the tidal zone on rock at the sea, rock pools; the strand line is tuft_place.comp's)    // (terrain_rm_main_water.glsl TUMBLING WATER: rapi... | The sea's shore and life: seaweed, the tidal zone, the strand line, gulls, fish (2026-12-01) |
| `VIBE_NO_SHORE_KIT` | `engine/vk_engine/nature/rock_bake.cpp`, `engine/vk_engine/nature/rock_formations.cpp`, `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | Shores: bank strip, shore kit, calm margins; shaded grass; the stream's seam (2026-11-26, night 2) |
| `VIBE_NO_SHORE_SDF` | `engine/vk_engine/water/water_fx.cpp`, `engine/vk_engine/water/water_sim.cpp` |  | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_NO_SIDE_MOUTH` | `engine/highway.cpp` | ... and Shoreside's road on the south highway (highway.h Junction kSideMouth; VIBE_NO_SIDE_MOUTH=1: the field's raw union). | Highways: roads from a line (2026-11-22) |
| `VIBE_NO_SIGNALS` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/places/signals.cpp` | nobody. Without the lights, VIBE_NO_SIGNALS, it gives way as before.) | World sound and live engines (2026-11-30) |
| `VIBE_NO_SIGNS` | `engine/vk_engine/places/highway_furniture.cpp` |  | Highways: roads from a line (2026-11-22) |
| `VIBE_NO_SIREN` | `engine/vk_engine/jeep.cpp` |  | Cars strike cars; traffic that follows and overtakes; the military police (2026-11-25, night) |
| `VIBE_NO_SKIN_BLUR` | `engine/vk_engine/render/skin_blur.cpp` |  | People who look like people; what people carry (2026-11-27) |
| `VIBE_NO_SKY_SNAP` | `engine/vk_engine/render/light_port.cpp`, `engine/vk_engine/render/radiance_cache.cpp` | VIBE_NO_SKY_SNAP=1 / VIBE_NO_HIT_ALBEDO=1: the same as VIBE_LP_SKY_RESCALE=0 / VIBE_LP_BOUNCE_ALBEDO=0 | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_NO_SLOPED_RIVER` | `engine/vk_engine/water/water_fx.cpp`, `engine/vk_engine/water/water_wet.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_NO_SNOW_TRACKS` | `engine/vk_engine/render/post_fx.cpp` |  | Post effects after the reference game (2026-11-26) |
| `VIBE_NO_SOLVER` | `engine/vk_engine/water/water_solver.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_NO_SOUND_OCCL` | `engine/vk_engine/sound_env.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_NO_SOUTH_HIGHWAY` | `engine/highway.cpp` |  | The south highway and its interchange (2026-11-30) |
| `VIBE_NO_SPEAK_BODY` | `engine/vk_engine/player_body.cpp` | VIBE_NO_SPEAK_BODY=1: the player's body does not move with his line in a talk (no nods, tilt, talking hand, soldier's jaw - as before 2026-12-10) | Brows that are brows; the player's body speaks; the soldier's jaw (2026-12-10, agent "brows") |
| `VIBE_NO_SPOTTING` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/npc_world.cpp` | their kind (car_part_key). After every other car: the ones before keep their numbers. VIBE_NO_SPOTTING=1: none. | The plane spotters' viewpoint (item 18) |
| `VIBE_NO_SPRAY` | `engine/vk_engine/water/water_spray.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_NO_SSDM` | `engine/vk_engine/render/ssdm.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_STAFF_LANE` | `engine/vk_engine/places/gates.cpp` | VIBE_NO_STAFF_LANE=1: the airbase without its staff lane's boom and its commuters' lane (the model stays): the gate as before. | The airfield's mouth, third round: the staff lane, a quicker way out (2026-12-07, agent "gate") |
| `VIBE_NO_STAFF_PARK` | `engine/vk_engine/npc_world.cpp` | VIBE_NO_STAFF_PARK=1: as before. | The staff car park (item 25) |
| `VIBE_NO_STATIC_CLUSTERS` | `engine/vk_engine/render/cluster_draw.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_STATION_GAP` | `engine/highway.cpp` |  | Road joins, third look (2026-12-04) |
| `VIBE_NO_STATION_MUSIC` | `engine/vk_engine/places/station_detail.cpp` |  | Fine detail and music (2026-12-03) |
| `VIBE_NO_STEPS` | `engine/vk_engine/core/game_loop.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_STREAM_BOULDERS` | `engine/vk_engine/nature/rock_formations.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_NO_STREAM_RELIEF` | `engine/vk_engine/water/water_fx.cpp`, `engine/vk_engine/water/water_wet.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_NO_STREAM_SEAM_FIX` | `engine/vk_engine/water/water_wet.cpp`, `engine/water_course.cpp` | water_course.glsl wc_stream_at: the segment by reach, not by distance | Shores: bank strip, shore kit, calm margins; shaded grass; the stream's seam (2026-11-26, night 2) |
| `VIBE_NO_SUMMER_SHADER` | `engine/vk_engine/render/world_render.cpp` | compiled when first wanted |  |
| `VIBE_NO_SURF` | `engine/vk_engine/water/water_fx.cpp`, `engine/vk_engine/water/water_spray.cpp`, `engine/vk_engine/water/water_wet.cpp` |  | Water after the reference game: wind, swell, surf, caustics, the river's current (2026-11-26) |
| `VIBE_NO_SWAY` | `engine/vk_engine/people/sway_people.cpp` | VIBE_NO_SWAY=1: loose cloth and long hair are carried rigidly by the body, as before 2026-12-09 (to compare) | Sway: loose cloth and long hair on spring bones (2026-12-09, agent "sway") |
| `VIBE_NO_TABLE_TOP` | `anim/limb_guard.cpp` | VIBE_NO_TABLE_TOP=1: a table's, counter's or desk's top is a plain box for the arms too - out through its nearest face, the underside included (as before 202... | Animation round 3 (2026-12-09, agent "anim3"): an arm that snapped under a table, shot people "flying", the player in a talk |
| `VIBE_NO_TALK_PRESENCE` | `engine/vk_engine/player_body.cpp` | VIBE_NO_TALK_PRESENCE=1: in a talk the player's body aims after the film camera and stands as the idle take has him (as before 2026-12-09, to compare) | Animation round 3 (2026-12-09, agent "anim3"): an arm that snapped under a table, shot people "flying", the player in a talk |
| `VIBE_NO_TAXI` | `engine/vk_engine/people/taxi_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NO_TERRAIN_OCCL` | `engine/vk_engine/terrain/terrain_patches.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NO_TEX_CACHE` | `engine/tex_cache.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_NO_TEX_STREAM` | `engine/vk_engine/core/tex_stream_gpu.cpp` |  | Texture streaming |
| `VIBE_NO_TIDE` | `engine/vk_engine/water/water_solver.cpp` |  |  |
| `VIBE_NO_TRACK` | `engine/highway.cpp`, `engine/race_track.cpp` | VIBE_NO_TRACK=1: the home level without its dirt race track | The dirt race track (2026-12-04) |
| `VIBE_NO_TRACK_DRESS` | `engine/vk_engine/places/race_track.cpp` | VIBE_NO_TRACK_DRESS=1: the race track as before 2026-12-06 - the first kit only, no cones, drums, bale walls, hoardings, fences, stands (its ramps stay: they... | The race track dressed: loose things, hoardings, half-width ramps (2026-12-06) |
| `VIBE_NO_TUFTS` | `engine/vk_engine/nature/plant_gpu.cpp`, `engine/scatter.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_TUFTS_GPU` | `engine/vk_engine/nature/plant_gpu.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_TUMBLE` | `engine/vk_engine/water/water_spray.cpp`, `engine/vk_engine/water/water_wet.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_NO_TYRE_SQUEAL` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_NO_VAULT` | `game/player.cpp` | VIBE_NO_VAULT=1: the player never vaults over a low box (game/vault.h; jumping it as before) | `src/engine/vk_engine/` by topic |
| `VIBE_NO_VOICE` | `engine/vk_engine/people/talk.cpp` | VIBE_NO_VOICE=1: a talk's recorded lines are not played (the mouth follows the text, as before the voices) | Talking to people (2026-12-07) |
| `VIBE_NO_VSPACE` | `engine/vk_engine/people/vehicle_space_world.cpp` |  | One space for every vehicle: no vehicle passes through another (2026-12-01) |
| `VIBE_NO_VTEX` | `engine/tex_pack.cpp` |  | A release ships packed assets (2026-12-01) |
| `VIBE_NO_VTEX_WRITE` | `engine/tex_cache.cpp` | VIBE_NO_VTEX_WRITE=1: no <source>.vtex is written next to a texture file (its copy goes to the cache folder) | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_NO_WANTED` | `engine/vk_engine/people/wanted_world.cpp` | VIBE_NO_WANTED=1: no stars, no hunt, no fire | Wanted: stars, the police hunt, armed people who fire (2026-12-10, agent "wanted") |
| `VIBE_NO_WATER_FROXEL` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_WATER_GROWTH` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_WATER_REFRACT` | `engine/vk_engine/water/water_sim.cpp` |  | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_NO_WATER_ROCKS` | `engine/vk_engine/nature/rock_formations.cpp` |  | The stream, running water, rocks in the water (2026-11-26, later) |
| `VIBE_NO_WATER_SKY_AMB` | `engine/vk_engine/water/water_sim.cpp` |  | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_NO_WATER_TAA` | `engine/vk_engine/render/frame.cpp`, `engine/vk_engine/render/rr_guides.cpp` | z: water keeps less history, taau.frag | World sound and live engines (2026-11-30) |
| `VIBE_NO_WET_BAND` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_WET_SNOW_RULE` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_NO_WIND_FLUID` | `engine/vk_engine/terrain/wind_fluid.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_WORKS` | `engine/vk_engine/people/works_world.cpp` |  | The road works: the depot, the repair teams (2026-12-04) |
| `VIBE_NO_WORKS_DEPOT` | `engine/highway.cpp`, `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/people/works_world.cpp` +1 | The road works depot's people (tools/works/make_depot.py writes its nav; "dress worker"). VIBE_NO_WORKS_DEPOT=1: none. | The road works: the depot, the repair teams (2026-12-04) |
| `VIBE_NO_WORLD_VEG` | `engine/vk_engine/nature/veg_stream.cpp`, `engine/vk_engine/player/animlab.cpp` |  | Levels of detail and shader builds |
| `VIBE_NO_WORN_ROCKS` | `engine/vk_engine/nature/rock_bake.cpp`, `engine/vk_engine/nature/rock_formations.cpp`, `engine/vk_engine/nature/rock_formations_gpu.cpp` |  |  |
| `VIBE_NPC_ACT` | `engine/vk_engine/npc_world.cpp` |  |  |
| `VIBE_NPC_BRAIN` | `engine/vk_engine/npc_world.cpp` |  | The brain: one scheduler for every NPC agent's level of simulation (2026-12-04) |
| `VIBE_NPC_CAM` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/player_body.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_NPC_CAM_AT` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/player_body.cpp` | VIBE_NPC_CAM_AT=<frame>:<spec>;<frame>:<spec>..: VIBE_NPC_CAM specs by frame (several people in one run) | Officers who look like officers; the NPCs' weapon hold (2026-12-10, agent "cops") |
| `VIBE_NPC_CAM_MOVE` | `engine/vk_engine/npc_world.cpp` | VIBE_NPC_CAM_MOVE=<deg/s>,<m/s>,<from frame>[,<m/s up>]: the VIBE_NPC_CAM eye moves (captures) | The loading screen (2026-12-03) |
| `VIBE_NPC_CAM_STAY` | `engine/vk_engine/npc_world.cpp` |  | Animation round 5 (2026-12-09, agent "anim5"): shot bodies thrown by their reaction clip, small people, arms in the air, the player's height |
| `VIBE_NPC_CAR_LANE_Y` | `engine/vk_engine/jeep.cpp` | height and the pitch of its way are good enough. VIBE_NPC_CAR_LANE_Y=1: as before everywhere. | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_NPC_CAR_POOL` | `engine/vk_engine/jeep.cpp` | for cars that move: 26 until 2026-12-01; the cars that stand have a pool of their own, below | The commuters: cars that drive to the tower, park, and go in (2026-12-01) |
| `VIBE_NPC_DESK` | `engine/vk_engine/npc_world.cpp` |  | People in the pavilion and on the launch pad; the walk that read as the walking dead (2026-11-26) |
| `VIBE_NPC_FACE` | `engine/vk_engine/npc_world.cpp` |  |  |
| `VIBE_NPC_FAST` | `engine/vk_engine/npc_world.cpp`, `engine/vk_engine/people/vehicle_space_world.cpp`, `engine/vk_engine/places/signals.cpp` | VIBE_NPC_FAST=<n>: n times as fast - to watch an hour of their life in minutes | People and cars that live their own life: the NPC engine (2026-11-24) |
| `VIBE_NPC_FAST_UNTIL` | `engine/vk_engine/npc_world.cpp` | VIBE_NPC_FAST_UNTIL=<frame>: VIBE_NPC_FAST only up to that frame (captures) |  |
| `VIBE_NPC_GESTURE` | `engine/vk_engine/npc_world.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_NPC_NO_CARRY` | `engine/vk_engine/npc_world.cpp` |  | People who look like people; what people carry (2026-11-27) |
| `VIBE_NPC_NO_FRAME_SHIFT` | `engine/vk_engine/npc_world.cpp` | to compare | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_NPC_NO_LIFE` | `engine/vk_engine/npc_world.cpp` | VIBE_NPC_NO_LIFE=1: everybody as the clip has them, nobody in particular - to compare | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_NPC_NO_OBSTACLES` | `engine/vk_engine/jeep.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_NPC_NO_RIDE` | `engine/vk_engine/jeep.cpp` | VIBE_NPC_NO_RIDE=1: laid on the ground as before. Every flight of 0.12 s or more is logged ("[ride]"). | World sound and live engines (2026-11-30) |
| `VIBE_NPC_NO_RIDERS` | `engine/vk_engine/npc_world.cpp` | VIBE_NPC_NO_RIDERS=1: nobody in the cars - to compare a picture with and without them | NPC cars drive like cars; people in them; the edge that stopped a walker (2026-11-25) |
| `VIBE_NPC_NO_WALKERS` | `engine/vk_engine/npc_world.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_NPC_PARKED_POOL` | `engine/vk_engine/jeep.cpp` |  | The commuters: cars that drive to the tower, park, and go in (2026-12-01) |
| `VIBE_NPC_UPRIGHT` | `engine/vk_engine/npc_world.cpp` |  | Station and NPC fixes of the same round (2026-11-25) |
| `VIBE_NPC_WARM` | `engine/vk_engine/npc_world.cpp` |  | NPC cars drive like cars; people in them; the edge that stopped a walker (2026-11-25) |
| `VIBE_OLD_BRAKE_LAMP` | `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_OLD_BRIDGE_ENDS` | `engine/highway.cpp` | VIBE_OLD_BRIDGE_ENDS=1: as before 2026-12-05 (the field's "far" and the deck both from the span's very end). | Roads round of 2026-12-05: bridge ends, decks as the physics feels them, the ramps' gaps, dirt roads, tyre tracks |
| `VIBE_OLD_DECK_BOXES` | `engine/vk_engine/places/bridges.cpp` | VIBE_OLD_DECK_BOXES=1: the boxes as before (a box round each metre of deck, a cube for each metre of parapet) | Roads round of 2026-12-05: bridge ends, decks as the physics feels them, the ramps' gaps, dirt roads, tyre tracks |
| `VIBE_OLD_DIFF` | `engine/cage_car.cpp` | differential's. Between the axles of a four-wheel drive it stays the pull below. VIBE_OLD_DIFF=1: as before.) | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_OLD_DUSK` | `engine/vk_engine/core/descriptors.cpp`, `engine/vk_engine/render/environment.cpp` | of it: the meadow and the snow stood day-bright under a black sky. VIBE_OLD_DUSK=1: as before.) | World sound and live engines (2026-11-30) |
| `VIBE_OLD_EYES` | `engine/vk_engine/render/light_port.cpp` |  | People who look like people; what people carry (2026-11-27) |
| `VIBE_OLD_GIVEWAY` | `npc/commute.cpp` |  |  |
| `VIBE_OLD_HANDBRAKE` | `engine/cage_car.cpp` | VIBE_OLD_HANDBRAKE=1: the handbrake as before 2026-12-05 (the kind's whole torque, the engine left on the locked rear wheels, the axles held together) | The cage car's limits: rolls, top speeds, the handbrake, the skid pad (2026-12-05) |
| `VIBE_OLD_KEY_LOCK` | `engine/vk_engine/jeep.cpp` | VIBE_OLD_KEY_LOCK=1: as before.) | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_OLD_LEVEL` | `engine/vk_engine/jeep.cpp` | VIBE_OLD_LEVEL=1: as before. VIBE_LOG_STUCK=1 says each car the old rule would have put under a deck. | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_OLD_LIGHTS` | `engine/vk_engine/render/lights.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_OLD_MUSCLE` | `engine/vk_engine/jeep.cpp` | The handbrake turns it off (a slide asked for); a burnout is the handbrake's. VIBE_OLD_MUSCLE=1: as before. | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_OLD_NPC_LEAN` | `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_OLD_OUTLINE` | `engine/cage_car.cpp`, `engine/physics_world.cpp` | VIBE_OLD_OUTLINE=1: the car touches the world with its cage's corners only (no belt line, no crowned roof) | The cage car's limits: rolls, top speeds, the handbrake, the skid pad (2026-12-05) |
| `VIBE_OLD_PEOPLE_LIGHT` | `engine/vk_engine/people/people_caps.cpp` | VIBE_OLD_PEOPLE_LIGHT=1: people lit as after round one of 2026-12-07 (to compare round two) | People's light, round two: hair, fine shade, materials, lamp shade, tee (2026-12-07, agent "plight2") |
| `VIBE_OLD_REVERSE` | `engine/vk_engine/jeep.cpp` | clutch home by the time it stands. VIBE_OLD_REVERSE=1: as before. |  |
| `VIBE_OLD_ROCKS` | `engine/vk_engine/nature/rock_formations.cpp`, `engine/world_props.cpp` | stack becomes a boulder, not the upright pillars. VIBE_OLD_ROCKS=1: as before. | World sound and live engines (2026-11-30) |
| `VIBE_OLD_ROLLING` | `engine/cage_car.cpp` | VIBE_OLD_ROLLING=1: no rolling resistance on the road (as before 2026-12-05) | The cage car's limits: rolls, top speeds, the handbrake, the skid pad (2026-12-05) |
| `VIBE_OLD_SEA` | `engine/vk_engine/water/water_sim.cpp` | slope variance in the glint (2026-12-01; terrain_raymarch.frag wt_sea_new); VIBE_OLD_SEA=1: 1, as before) | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_OLD_SEA_LOOK` | `engine/vk_engine/water/water_wet.cpp` | terrain_rm_main_water.glsl: THE ROUGH SEA'S MIRROR, THE SEA'S WHITE - 2026-12-03 | World sound and live engines (2026-11-30) |
| `VIBE_OLD_SEA_STRIPES` | `engine/vk_engine/water/water_wet.cpp` | VIBE_OLD_SEA_STRIPES=1: the sea as before 2026-12-04 - windrows to the horizon, slicks in hard bands (terrain_rm_water.glsl wt_windrows, terrain_rm_main_wate... | The render round of 2026-12-04 (night): sea stripes, dry patches in the grass, lamps in the rain, a change of season |
| `VIBE_OLD_SEA_TILES` | `engine/vk_engine/water/water_wet.cpp` | VIBE_OLD_SEA_TILES=1: the sea from afar as before 2026-12-07 - the 41 m cascade's one pattern ruled to the horizon (water_waves.glsl ww_fft_slope_var_sea) | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_OLD_SIGN_CARDS` | `engine/vk_engine/render/part_impostor.cpp` | VIBE_OLD_SIGN_CARDS=1: a self-lit picture on a far card at a light's day strength (0.12, not 0.45), as before 2026-12-12 (a before / after picture) |  |
| `VIBE_OLD_SLIDE` | `engine/cage_car.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_OLD_SLOPE` | `engine/cage_car.cpp`, `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_OLD_TC` | `engine/vk_engine/jeep.cpp` | VIBE_OLD_TC=1: as before.) | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_OLD_TURNS` | `npc/npc_people.cpp` | VIBE_OLD_TURNS=1: as before 2026-12-11 (to compare) | Turning corners: a walker's way as a curve, and WalkAhead (2026-12-11, agent "turns") |
| `VIBE_OLD_TURN_ANIM` | `engine/vk_engine/npc_world.cpp` | VIBE_OLD_TURN_ANIM=1: the NPC bodies' motion matching without their way ahead (as before 2026-12-11, to compare) | Turning corners: a walker's way as a curve, and WalkAhead (2026-12-11, agent "turns") |
| `VIBE_OLD_TYRE_FEEL` | `engine/cage_car.cpp` | no warning. VIBE_OLD_TYRE_FEEL=1: as before (60 / 1.32, the slide's fall as below without the * 0.3 and + 0.05). | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_OLD_WATER_PASS` | `engine/vk_engine/water/water_wet.cpp` | VIBE_OLD_WATER_PASS=1: the water pass's work as before 2026-12-05 (terrain_rm_main_water.glsl WOPT: the same picture, slower) | The terrain in passes: hit, ground, water (2026-11-27) |
| `VIBE_PARTS_UNCACHED` | `engine/vk_engine/places/castle_mesh.cpp` | VIBE_PARTS_UNCACHED=1: made again at every call, as before (to compare). | World sound and live engines (2026-11-30) |
| `VIBE_PART_IMP_DEBUG` | `engine/vk_engine/render/part_impostor.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_PART_IMP_OLD` | `engine/vk_engine/render/part_impostor.cpp` | VIBE_PART_IMP_OLD=1: far cards only for the four lists of before 2026-12-04 | World sound and live engines (2026-11-30) |
| `VIBE_PART_IMP_PX` | `engine/vk_engine/render/part_impostor.cpp` |  | Cluster LOD (Nanite-style) - rocks |
| `VIBE_PEOPLE_CAPS_DEBUG` | `engine/vk_engine/people/people_caps.cpp` |  | People's light: patches, contact shade, clothes through limbs (2026-12-07, agent "plight") |
| `VIBE_PEOPLE_CAPS_MAX` | `engine/vk_engine/people/people_caps.cpp` | VIBE_PEOPLE_CAPS_MAX=<n>: at most n people (default and most pk::kPeople) - to weigh the cost | People's light: patches, contact shade, clothes through limbs (2026-12-07, agent "plight") |
| `VIBE_PEOPLE_FLAT` | `engine/vk_engine/core/descriptors.cpp` | people lit as before 2026-12-01: to compare, to measure | World sound and live engines (2026-11-30) |
| `VIBE_PEOPLE_GEAR` | `engine/vk_engine/player_body.cpp` | VIBE_PEOPLE_GEAR=<0 none, 1 helmet, 2 cap>: everybody wears that (test captures of the headgear's fit). |  |
| `VIBE_PEOPLE_HEAD` | `engine/vk_engine/player_body.cpp` |  | People who look like people; what people carry (2026-11-27) |
| `VIBE_PEOPLE_OUTFIT` | `engine/vk_engine/player_body.cpp` | VIBE_PEOPLE_OUTFIT=<n>[,<w>]: everybody who has outfit n (state/people.h kOutfit*: men 1-5, 9-11; women 0, 2, 4, 6-8, 12, 13) wears it - the women w if given... | People's light, round two: hair, fine shade, materials, lamp shade, tee (2026-12-07, agent "plight2") |
| `VIBE_PEOPLE_SCALP` | `engine/vk_engine/player_body.cpp` | VIBE_PEOPLE_SCALP=<0..1>: every man's scalp hair that much (0 shaved), no hair cards (captures of a shaved head) | People's light, round two: hair, fine shade, materials, lamp shade, tee (2026-12-07, agent "plight2") |
| `VIBE_PFX_AGX_LOOK` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_AUTO_EXPOSURE` | `engine/vk_engine/render/post_fx.cpp` |  | Post effects after the reference game (2026-11-26) |
| `VIBE_PFX_COLORBLIND_MODE` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_DOF_STRENGTH` | `engine/vk_engine/render/post_fx.cpp` |  | Post effects after the reference game (2026-11-26) |
| `VIBE_PFX_EXPOSURE_COMP_EV` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_EXPOSURE_INDOOR` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_EXPOSURE_SPEED_DOWN` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_EXPOSURE_SPEED_UP` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_GLARE_STRENGTH` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_LTM_STRENGTH` | `engine/vk_engine/render/post_fx.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_PFX_MOTION_BLUR` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_MOTION_BLUR_CAMERA` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_PARTICLE_FOG_LIGHT` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_SNOW_TRACKS` | `engine/vk_engine/render/post_fx.cpp` |  |  |
| `VIBE_PFX_TONEMAP` | `engine/vk_engine/render/post_fx.cpp` |  | Post effects after the reference game (2026-11-26) |
| `VIBE_PHYS_THREADS` | `engine/physics_world.cpp` | VIBE_PHYS_THREADS=<n>: the physics' worker threads (0: the frame thread alone); -1: one a core, normal priority, as before 2026-12-10 (to compare) | Frame hitches on a busy machine: `tlas`, `+physics`, the traced trees (2026-12-10, agent "hitch", second part) |
| `VIBE_PILOT_EYE` | `engine/vk_engine/vehicles/pilot.cpp` |  |  |
| `VIBE_PIPELINE_COMPILE_BUDGET_GB` | `engine/vk_pipelines.cpp` |  | First start: shaders compile while you play |
| `VIBE_PIPELINE_COMPILE_JOBS` | `engine/vk_pipelines.cpp` |  | First start: shaders compile while you play |
| `VIBE_PKG_NO_BATCH` | `engine/vk_engine/places/package_stream.cpp` | VIBE_PKG_NO_BATCH=1: a streamed place package's parts one submit per upload and per build, as before 2026-12-10 (to compare) | Loading and hiccups while moving, 2026-12-10 (agent "hitch") |
| `VIBE_PLACE_CACHE_MB` | `engine/place_fetch.cpp` | VIBE_PLACE_CACHE_MB=<n>: the fetched place packages' cache (cache:places) is kept under n megabytes (4096): after a fetch the folders used longest ago are de... | On-demand download of place packages: a minimal working version (2026-12-10, agent "planet") |
| `VIBE_PLACE_FAR_ONLY` | `engine/vk_engine/places/castle_mesh.cpp` |  | Places stream (2026-12-04, second round of the start-up work) |
| `VIBE_PLACE_IN` | `engine/vk_engine/places/castle_mesh.cpp` |  | Places stream (2026-12-04, second round of the start-up work) |
| `VIBE_PLACE_INDEX` | `engine/place_package.cpp` | VIBE_PLACE_INDEX=0: a package folder's packed index (places.index) is not used - every manifest is read at start-up, as before step F | Step F: the packed index, lazy sidecars, colliders of their own, a package that arrives (2026-12-09, agent "pkgd") |
| `VIBE_PLACE_LOD` | `engine/vk_engine/places/package_stream.cpp` | VIBE_PLACE_LOD=<id>:<n>[,..]: that package at its level n whatever the distance (0 = the nearest) | In the engine |
| `VIBE_PLACE_NO_CARS` | `engine/vk_engine/places/package_stream.cpp` | VIBE_PLACE_NO_CARS=<id>[,<id>..]: no parked cars in those packages' bays | In the engine |
| `VIBE_PLACE_NO_DETAIL` | `engine/vk_engine/places/package_stream.cpp` | VIBE_PLACE_NO_DETAIL=<id>[,<id>..]: those packages' `detail` files (a building's dressing) are never read | In the engine |
| `VIBE_PLACE_NO_TIME_BUDGET` | `engine/vk_engine/places/castle_mesh.cpp` | VIBE_PLACE_NO_TIME_BUDGET=1: triangles only, as before) | Video memory and RAM, and loading stalls (2026-12-05) |
| `VIBE_PLACE_OUT` | `engine/vk_engine/places/castle_mesh.cpp` |  | Places stream (2026-12-04, second round of the start-up work) |
| `VIBE_PLACE_PACKAGES` | `engine/place_package.cpp` | VIBE_PLACE_PACKAGES=<folder>[;<folder>...]: place packages from outside assets/ (engine/place_package.h) | 3. Places as packages, read through one resource layer |
| `VIBE_PLACE_PLOT_LOD` | `engine/vk_engine/places/package_stream.cpp` | VIBE_PLACE_PLOT_LOD=<id>:<n>[,..]: every plot of that package's designs at level n whatever the distance (0 shell + props, 1 plain, 2 box) | The specification (format 2; `engine/place_package.h` is the reader, tests `[package]` `[pkglevels]`) |
| `VIBE_PLACE_REMOTE` | `engine/place_fetch.cpp` | VIBE_PLACE_REMOTE=<base URL>: place packages fetched on demand from there (file:///<folder>, http://host[:port]/path or https://..) into cache:places - engin... | Step N: late arrival - doors, people, roads (2026-12-10, agent "planet2") |
| `VIBE_PLANTS_FIRST` | `engine/vk_engine/render/frame.cpp` | VIBE_PLANTS_FIRST=0/1: the small plants drawn after the ground as before (0) / before it (1), whatever the setting | Woods, third round (2026-12-06, "forest3"): the frame at render scale 0.5; the small plants go first; pixels that are not the ground's |
| `VIBE_PLANT_SKIP` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_PLAYER_MH` | `engine/vk_engine/player_body.cpp` | VIBE_PLAYER_MH=<0 the soldier, 1 the MetaHuman man, 2 the woman>: the player's body (settings player_mh) | MetaHuman people, stage 1: a man and a woman beside the old people (2026-12-08, agent "mh1") |
| `VIBE_PLAYER_MH_OUTFIT` | `engine/vk_engine/player_body.cpp` | VIBE_PLAYER_MH_OUTFIT=<k>: the player's MetaHuman body wears outfit k of its identity (pictures of an outfit on a body one can steer; its colours stay the pl... | Sway: loose cloth and long hair on spring bones (2026-12-09, agent "sway") |
| `VIBE_POWER_WIRES_THIN` | `engine/vk_engine/places/power_lines.cpp` | VIBE_POWER_WIRES_THIN=1: the wires at their true width at every distance, opaque (the crawl the ribbons' rule takes away) | The power station and the power lines (2026-12-06) |
| `VIBE_PRESENT_IMMEDIATE` | `engine/vk_engine/core/setup.cpp` |  |  |
| `VIBE_PROF_ALWAYS` | `engine/vk_engine/core/gfx_quality.cpp` | VIBE_PROF_ALWAYS=1: the GPU pass times once a second in every state (the menu too). | Levels of detail and shader builds |
| `VIBE_PROF_SWEEP` | `engine/vk_engine/core/gfx_quality.cpp` |  | Levels of detail and shader builds |
| `VIBE_PROF_SWEEP_N` | `engine/vk_engine/core/gfx_quality.cpp` | VIBE_PROF_SWEEP_N=<n>: the first n steps of the list, then "base again" | Levels of detail and shader builds |
| `VIBE_PROF_SWEEP_ONLY` | `engine/vk_engine/core/gfx_quality.cpp` | VIBE_PROF_SWEEP_ONLY=<label prefix>, e.g. "terrain": only those steps, with "base" first and last | Levels of detail and shader builds |
| `VIBE_PROF_SWEEP_REPEAT` | `engine/vk_engine/core/gfx_quality.cpp` | VIBE_PROF_SWEEP_REPEAT=<k>: the list k times over - under a busy GPU take the least of each step | Levels of detail and shader builds |
| `VIBE_PROF_WARM` | `engine/vk_engine/core/gfx_quality.cpp` | VIBE_PROF_WARM=<frames> | Levels of detail and shader builds |
| `VIBE_QUARRY_CAM` | `engine/vk_engine/places/quarry.cpp` | VIBE_QUARRY_CAM=tip: the lorries stand still once the eye has been put by one tipping - a still to look at | The sandstone quarry and its lorries (2026-12-01) |
| `VIBE_QUARRY_LORRIES` | `engine/vk_engine/places/quarry.cpp` |  | The sandstone quarry and its lorries (2026-12-01) |
| `VIBE_QUARRY_TEST_TIP` | `engine/vk_engine/places/quarry.cpp` |  | The sandstone quarry and its lorries (2026-12-01) |
| `VIBE_RAGDOLL_DEBUG` | `engine/vk_engine/people/ragdoll.cpp` |  | Ragdolls (`vk_engine/people/ragdoll.cpp`, `PhysicsWorld::add_ragdoll`) |
| `VIBE_RAG_FIELD_CLOSE` | `engine/vk_engine/people/ragdoll.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_RAG_SOLDIER_JOINTS` | `engine/vk_engine/people/ragdoll.cpp` |  | Skeleton round (2026-12-08, agent "skel2"): seats, the women's arms, a shoulder, the ragdoll on its own joints, free arms |
| `VIBE_RAG_SOLDIER_SIZE` | `engine/vk_engine/people/ragdoll.cpp` | VIBE_RAG_SOLDIER_SIZE=1: every body on the soldier's part sizes (as before 2026-12-08) | MetaHuman people, stage 2b: crossed arms, each body's ragdoll, seats and the wheel (2026-12-08, agent "mh2b") |
| `VIBE_READY` | `engine/vk_engine/player_body.cpp` | VIBE_READY="x,y,z": where the weapon is held when NOT aiming, in the player's own view - right, up, towards the eye |  |
| `VIBE_READY_TP` | `engine/vk_engine/player/tps.cpp` | VIBE_READY_TP="x,y,z": another place for the butt at the low ready, from the shoulder's offset - right, up, back | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_REGIONS_HOME_FULL` | `engine/vk_engine/terrain/regions.cpp` | VIBE_REGIONS_HOME_FULL=1: a change over home makes the whole grid again (texture, physics, mesh), as before 2026-12-05 | World sound and live engines (2026-11-30) |
| `VIBE_REGION_DIR` | `engine/vk_engine/terrain/regions.cpp` |  | Start-up: the timeline and what was done about it (2026-12-04) |
| `VIBE_REGION_NEW` | `engine/vk_engine/terrain/regions.cpp` |  | 5. Authoring |
| `VIBE_REGION_TEST` | `engine/vk_engine/terrain/regions.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_RM_QUAD` | `engine/vk_engine/render/light_port.cpp` | VIBE_RM_QUAD=0/1: the ground's shadow rays shared in 2 x 2 quads off / on (else the setting terrain_quad_share) | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_RM_QUAD_LONE` | `engine/vk_engine/render/light_port.cpp` | VIBE_RM_QUAD_LONE=0/1: a ground pixel whose 2 x 2 quad is not whole traces the whole ray set as before (0) / its own quarter (1, the default) | Woods, third round (2026-12-06, "forest3"): the frame at render scale 0.5; the small plants go first; pixels that are not the ground's |
| `VIBE_RM_SKIP` | `engine/vk_engine/core/descriptors.cpp` | VIBE_RM_SKIP=<bits>: leave sections of the terrain shader out, to measure them (terrain_raymarch.frag RMDBG) | Levels of detail and shader builds |
| `VIBE_ROAD_BAKE` | `engine/highway.cpp` | VIBE_ROAD_BAKE=0: the road network is always searched, the baked file (assets/world/home.roadnet) is not read | Highways as data: the bake, and roads by id (2026-12-10, agent "roads"; steps (a) and (b) of the plan above) |
| `VIBE_ROAD_BAKE_VERIFY` | `engine/highway.cpp` | VIBE_ROAD_BAKE_VERIFY=1: the roads are searched (timed), then read from the baked file as usual (timed) and the two states compared bit for bit in the log; t... | Highways as data: the bake, and roads by id (2026-12-10, agent "roads"; steps (a) and (b) of the plan above) |
| `VIBE_ROAD_FIELD_NO_REDO` | `engine/vk_engine/places/highway_field.cpp` | VIBE_ROAD_FIELD_NO_REDO=1: a new road field does not have the baked ground drawn again where it brings road (before 2026-12-11: roads drawn as grass after a ... | Roads after the traffic re-check: asphalt after a fast travel, pavements one stands on (2026-12-11, agent "roadfix") |
| `VIBE_ROCKET_SIMTEST` | `engine/vk_engine/places/rocket.cpp` | VIBE_ROCKET_SIMTEST=1: fly the whole mission now, in numbers (the log). | Leaving the planet (state: 2026-11-18) |
| `VIBE_ROCKS_ON_ROADS` | `engine/road_clear.h` | rocks on a road counted and logged, but left standing (road_clear.h) | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_ROCK_BAKE_HALF` | `engine/vk_engine/nature/rock_bake.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_ROCK_BAKE_ONE_ARRAY` | `engine/vk_engine/nature/rock_bake.cpp` | one array for every kit, the 512 bakes doubled (A/B of the memory round) | File sizes and memory, third round (2026-12-06) |
| `VIBE_ROCK_FAR` | `engine/vk_engine/nature/rock_formations_gpu.cpp` | trees': object_far_, 3.8 km). VIBE_ROCK_FAR=<m> caps it (900 = as before). | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_ROCK_NO_ROAD_GATE` | `engine/vk_engine/nature/rock_formations.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_ROCK_WALK_OLD` | `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | The drive's hitches (2026-12-03) |
| `VIBE_ROOM_LAMPS_ROUND` | `engine/vk_engine/render/lights.cpp` | VIBE_ROOM_LAMPS_ROUND=1: all round, as before. | World sound and live engines (2026-11-30) |
| `VIBE_RT_PARKED_ALL` | `engine/vk_engine/render/rt.cpp` | VIBE_RT_PARKED_ALL=1: every part of them as before (to compare). | The commuters: cars that drive to the tower, park, and go in (2026-12-01) |
| `VIBE_SCAN_CUTS` | `engine/vk_engine/places/world.cpp` |  | The water reviewed (2026-11-26, late) |
| `VIBE_SCATTER_HILL_OCCL` | `engine/vk_engine/render/world_render.cpp` | VIBE_SCATTER_HILL_OCCL=1: plant cells behind a hill left out again (the old CPU test) | World sound and live engines (2026-11-30) |
| `VIBE_SEA_GRID_PX` | `engine/vk_engine/water/water_grid.cpp` | grid cell, pixels (2026-11-28: 8 -> 4, the crests were flat facets, "blocky waves"; 2026-12-01: 4 -> 2 - a steep wave's face seen from the front was still fa... |  |
| `VIBE_SEA_GRID_STRIP` | `engine/vk_engine/water/water_grid.cpp` | VIBE_SEA_GRID_STRIP=0: the list of six vertices a cell, as before 2026-12-05 (strips are the default) | The renderer round of 2026-12-04: measured first, then three fixes |
| `VIBE_SECURITY_CAM` | `engine/vk_engine/people/security_world.cpp` | VIBE_SECURITY_CAM=1: the eye by the first unit at a scene; =<s1>[,<s2>..]: pictures of its officer that long after | World sound and live engines (2026-11-30) |
| `VIBE_SERIAL_FRAMES` | `engine/vk_engine/render/frame.cpp` |  |  |
| `VIBE_SHADER_OVERRIDE_DIR` | `engine/vk_pipelines.cpp` |  | First start: shaders compile while you play |
| `VIBE_SHADOW_CACHE` | `engine/vk_engine/render/sun_shadow.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_SHADOW_CACHE_DEG` | `engine/vk_engine/render/sun_shadow.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_SHAFTS_LATE` | `engine/vk_engine/render/frame.cpp` |  |  |
| `VIBE_SHEET_LIP` | `engine/vk_engine/places/bridges.cpp` | VIBE_SHEET_LIP=1: a ramp's asphalt sheet ends 5 cm over the road it joins, as before 2026-12-11 (a before / after picture) | Roads after the traffic re-check: asphalt after a fast travel, pavements one stands on (2026-12-11, agent "roadfix") |
| `VIBE_SHOP_SYNC` | `engine/vk_engine/places/shop_goods.cpp` | VIBE_SHOP_SYNC=1: a shop bin's level is merged and its levels of detail made on the frame thread, as before 2026-12-10 (to compare) | Loading and hiccups while moving, 2026-12-10 (agent "hitch") |
| `VIBE_SHOT_AT` | `engine/vk_engine/car_smoke.cpp` | VIBE_SHOT_AT="<s>,<s>,...": pictures P_t0.png .. by seconds at the wheel; the last is the --screenshot one and ends the run | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SHOT_AT_MS` | `engine/vk_engine/net/net_audit.cpp` |  | Round 2 (2026-12-03, protocols 27 to 29): seen with two instances, more in the server module, the level in a file |
| `VIBE_SHOT_CAM` | `engine/vk_engine/game_loop_test.cpp` | VIBE_SHOT_CAM=orbit/dolly/path,...: the held camera makes a move (splash captures) | Levels of detail and shader builds |
| `VIBE_SHOT_CLOCK` | `engine/vk_engine.cpp` | VIBE_SHOT_CLOCK=1: the clock of water, wind, clouds, lamps (glfwGetTime) steps a 60th of a second a frame like the simulation - video captures at the game's ... |  |
| `VIBE_SHOT_FRAMES` | `engine/vk_engine/npc_world.cpp` |  | Animation round 5 (2026-12-09, agent "anim5"): shot bodies thrown by their reaction clip, small people, arms in the air, the player's height |
| `VIBE_SHOT_NO_BODY` | `engine/vk_engine/player_body.cpp`, `engine/vk_engine/render/world_render.cpp` | clean pictures on foot: no arms, no weapon - player_body.cpp | The loading screen (2026-12-03) |
| `VIBE_SHOT_NO_HUD` | `engine/vk_engine/places/race_game.cpp`, `engine/vk_engine/render/frame.cpp` | clean captures from the command line | The loading screen (2026-12-03) |
| `VIBE_SHOT_SEQ` | `engine/vk_engine/car_smoke.cpp` | VIBE_SHOT_SEQ=<every>,<count>: pictures before the --screenshot one, `every` frames apart | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SHOT_WAIT_FULL` | `engine/vk_engine.cpp`, `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/render/environment.cpp` +1 |  | Levels of detail and shader builds |
| `VIBE_SHOW_PLAN` | `engine/vk_engine/people/security_world.cpp` |  | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_SIREN_CAM` | `engine/vk_engine/people/vehicle_space_world.cpp` |  | One space for every vehicle: no vehicle passes through another (2026-12-01) |
| `VIBE_SIREN_GAIN` | `engine/vk_engine/jeep.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_SKIN_BLUR_MM` | `engine/vk_engine/render/skin_blur.cpp` | width of the scatter, metres (VIBE_SKIN_BLUR_MM, default 9) | People who look like people; what people carry (2026-11-27) |
| `VIBE_SKIP_SP` | `engine/vk_engine/nature/plant_gpu.cpp` | VIBE_SKIP_SP=<bit mask>: leave species out (to see which plant is which). | The sea's shore and life: seaweed, the tidal zone, the strand line, gulls, fish (2026-12-01) |
| `VIBE_SL_LOG` | `engine/vk_engine/render/dlss.cpp` | VIBE_SL_LOG=1: Streamline's own info lines too (verbose) | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_SMOKE_AIR` | `engine/vk_engine/smoke_volume.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_DETAIL` | `engine/vk_engine/smoke_volume.cpp` | The setting `smoke_detail` (0 low, 1 medium, 2 high, 3 ultra; VIBE_SMOKE_DETAIL wins). | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_DRAW_HIDDEN` | `engine/vk_engine/gpu_particles_gpu.cpp` |  | The renderer round of 2026-12-04: measured first, then three fixes |
| `VIBE_SMOKE_KIND_VIEW` | `engine/vk_engine/smoke_volume.cpp` | VIBE_SMOKE_KIND_VIEW=1: the smoke volume drawn by its kinds - red the dust's share, green the soot's, blue neither (tyre smoke) | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_LOOK` | `engine/vk_engine/smoke_volume.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_NO_MV` | `engine/vk_engine/smoke_volume.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_NO_WALLS` | `engine/vk_engine/car_smoke.cpp` | VIBE_SMOKE_NO_WALLS=1: the smoke's ground is the land alone, nothing that stands on it | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_OLD` | `engine/vk_engine/car_smoke.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_QUALITY` | `engine/gpu_particles.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_STRIPES` | `engine/vk_engine/smoke_volume.cpp` | VIBE_SMOKE_STRIPES=1: the smoke coloured red and blue in bands by where its air was (they turn as the air turns: a test of the rolls and of the carried detail) | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_TRACERS` | `engine/vk_engine/smoke_tracers.cpp` | VIBE_SMOKE_TRACERS=0: the tyre smoke's particle layer off (the eighth round's look) | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SMOKE_TUNE` | `engine/vk_engine/smoke_tracers.cpp`, `engine/vk_engine/smoke_volume.cpp` |  | Crash spectacle: wheels off, glass, sparks, engine fires (2026-12-05) |
| `VIBE_SMOKE_VOLUME` | `engine/vk_engine/smoke_volume.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_SOUND_HUD` | `engine/vk_engine/vehicles/pilot.cpp` |  |  |
| `VIBE_SOUTH_BEND` | `engine/highway.cpp` | VIBE_SOUTH_BEND=1: the south highway's corner 85 m after its start is laid as a round bend of ~100 m (off by default: it moves R3's landing; a bake hook) | Exits and junctions: the standard, an inventory, what the bake now refuses (2026-12-12, agent "exits") |
| `VIBE_SQUARE_DECK_ENDS` | `engine/vk_engine/places/bridges.cpp` | VIBE_SQUARE_DECK_ENDS=1: a bridge's or flyover's deck ends square, walkway and railing at full size to its last metre, as before 2026-12-12 (a before / after... | Terrain leftovers: the flyover's foot, the deck's ends, a sign's far card (2026-12-12, agent "terr3", second round) |
| `VIBE_SSDM_DEBUG` | `engine/vk_engine/render/ssdm.cpp` |  | Levels of detail and shader builds |
| `VIBE_SSDM_NO_BRUSHES` | `engine/vk_engine/render/ssdm.cpp` |  | Levels of detail and shader builds |
| `VIBE_SSDM_WHOLE` | `engine/vk_engine/part_lod.h` | VIBE_SSDM_WHOLE=1: displaced parts never take a coarser level (as before 2026-12-04) | World sound and live engines (2026-11-30) |
| `VIBE_STARTUP_BUILDS_OLD` | `engine/vk_pipelines.cpp` |  | Start-up: the timeline and what was done about it (2026-12-04) |
| `VIBE_START_AGAIN` | `engine/crash_handler.cpp`, `engine/log.cpp`, `engine/vk_engine/core/setup.cpp` | VIBE_START_AGAIN=<n>: set by the game itself for the copy it starts - how many times in a row it has started again | The second machine (AMD): revalidation and the checklist (2026-12-04) |
| `VIBE_STORY` | `engine/vk_engine/story/story.cpp` | VIBE_STORY=<scene>[:<frame>]: plays assets/story/<scene>.seq at that frame (default 60) | Story and cutscenes (2026-12-10, agent "intro") |
| `VIBE_STORY_AT` | `engine/vk_engine/story/story.cpp` | VIBE_STORY_AT=<seconds>: a story scene starts that far in (its actors stepped there) | Story and cutscenes (2026-12-10, agent "intro") |
| `VIBE_STORY_SHOTS` | `engine/vk_engine/story/story.cpp` | VIBE_STORY_SHOTS="<s>,<s>,...": story pictures <shot>_s0.png .. at those scene seconds; the last ends the run | The third lizard, its textures, the ground round the stone (2026-12-11, agent "lizard") |
| `VIBE_STREAM_ALL` | `engine/vk_engine/render/cluster_draw.cpp` | keep everything loaded | Cluster LOD (Nanite-style) - rocks |
| `VIBE_SWAY_WIND` | `engine/vk_engine/people/sway_people.cpp` | VIBE_SWAY_WIND=<x>: how much of the game's wind cloth and hair take (0.5) | Sway: loose cloth and long hair on spring bones (2026-12-09, agent "sway") |
| `VIBE_SW_STEPS` | `engine/vk_engine/water/water_solver.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_TALK_LAYER_WRAP` | `engine/vk_engine/npc_world.cpp` | VIBE_TALK_LAYER_WRAP=1: the bar group talker's calm arm layer wraps from its end to its start (as before 2026-12-10, to compare) | Leftovers: the bartender's brows and smile, long sleeves, out of a high cab, a talker's elbow, the keeper's wrists (2026-12-10, agent "left") |
| `VIBE_TALK_NO_UNBLOCK` | `engine/vk_engine/people/talk.cpp` | VIBE_TALK_NO_UNBLOCK=1: the talk's shots as placed, never moved for a clear view of the face (before / after pictures) | Talking to people (2026-12-07) |
| `VIBE_TALK_SIGHT_SWEEP` | `engine/vk_engine/people/talk.cpp` | VIBE_TALK_SIGHT_SWEEP=1: at a talk's start, the plain shots' view of her face from player stands along the counter, and what blocks it | Talking to people (2026-12-07) |
| `VIBE_TAXI_FAST` | `engine/vk_engine/people/taxi_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TAXI_FLY` | `engine/vk_engine/people/taxi_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TAXI_PLANES` | `engine/vk_engine/people/taxi_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TAXI_SHOT` | `engine/vk_engine/people/taxi_world.cpp` | ---- VIBE_TAXI_SHOT: a picture of a moment | World sound and live engines (2026-11-30) |
| `VIBE_TAXI_SHOT_EYE` | `engine/vk_engine/people/taxi_world.cpp` | VIBE_TAXI_SHOT_EYE=<ahead>,<right>,<up>: the eye from the aircraft, by hand | World sound and live engines (2026-11-30) |
| `VIBE_TAXI_TIPS` | `engine/vk_engine/people/taxi_world.cpp` | the wing tips, model units from the middle: out, up, back. VIBE_TAXI_TIPS=<out>,<up>,<back>: to try others | World sound and live engines (2026-11-30) |
| `VIBE_TAXI_TOUR` | `engine/vk_engine/people/taxi_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TERRAIN_BAKE` | `engine/vk_engine/core/settings.cpp` |  | Levels of detail and shader builds |
| `VIBE_TERRAIN_PATCHES` | `engine/vk_engine/core/settings.cpp` | VIBE_TERRAIN_PATCHES=0/1: the patch terrain or the march, whatever the file says | Levels of detail and shader builds |
| `VIBE_TEST_AAFIRE` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/vehicles/aa.cpp` | Test hook: VIBE_TEST_AAFIRE=1 keeps every gun firing, target or not. |  |
| `VIBE_TEST_AA_RIDGE` | `engine/vk_engine/vehicles/aa.cpp` | Test hook: VIBE_TEST_AA_RIDGE=1 - at frame 60 a gun with a ridge before it is found and one aircraft flies straight and level across behind the ridge and bac... | Weapons, deaths, aircraft, the rocket on the network (2026-11-27) |
| `VIBE_TEST_AIM` | `engine/vk_engine/core/game_loop.cpp`, `engine/vk_engine/render/post_fx.cpp` | Right mouse: aim. (Test hook: VIBE_TEST_AIM=1 holds it.) | "I want to change ..." -> open this |
| `VIBE_TEST_AIMASSIST` | `engine/vk_engine/player/aim_assist.cpp` | VIBE_TEST_AIMASSIST=walk[,<metres>]: a target of the test's own walks to and fro across the view, that far ahead (18 m) of where the player stands at frame 3... | Aim assist for the controller (2026-12-06) |
| `VIBE_TEST_AIR` | `engine/vk_engine/vehicles/air_combat.cpp` | VIBE_TEST_AIR=<frame>:<what>[<n>],...: g gun n s, b bomb, f flares, a afterburner n s, u gear up, p flaps notch, h AA target, m a missile at it, w camera on ... | The flown aircraft's systems, weapons and the AA's fire at it (2026-12-04) |
| `VIBE_TEST_ANIM_FROM` | `engine/vk_engine.cpp` | VIBE_TEST_ANIM_FROM=<seconds>: the animation clock reads that at the first game frame and runs on (a long play's water, wind and clouds without playing an hour) | Water round (2026-12-08, agent "water"): the river's racing waves, the beach's breakers, tyre-mark relief |
| `VIBE_TEST_ANIM_TIME` | `engine/vk_engine.cpp`, `engine/vk_engine/render/environment.cpp` |  | Graphics quality rows (2026-11-23) |
| `VIBE_TEST_AT_RIVER` | `engine/vk_engine/game_loop_test.cpp` |  | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_TEST_AT_STREAM` | `engine/vk_engine/game_loop_test.cpp` |  | Water round of 2026-11-27: the stream's edge, a longer stream, relief, the sea's waves, a falling river, waterfalls |
| `VIBE_TEST_AUTO_FPS` | `engine/vk_engine/core/gfx_quality.cpp` |  | Graphics quality rows (2026-11-23) |
| `VIBE_TEST_BAR_TOAST` | `engine/vk_engine/npc_world.cpp` | VIBE_TEST_BAR_TOAST=<s>: the bar's groups toast every <s> seconds (captures) | Fourth pass (2026-12-07): dance clips on the beat, groups that talk |
| `VIBE_TEST_BEACH` | `engine/vk_engine/npc_world.cpp` | VIBE_TEST_BEACH=<hour>[,<fair 0..1>[,<hours a minute>]]: the hour the NPC world is told (the beach's people keep hours: npc/beach_day.h) whatever the sky's c... | Second pass (2026-12-06, evening): cars, lying down, music, the night, detail |
| `VIBE_TEST_BLAST` | `engine/vk_engine/car_hits.cpp`, `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/vehicles/spacejets.cpp` |  | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_TEST_BLOOD` | `engine/vk_engine/render/blood_fluid_gpu.cpp` | VIBE_TEST_BLOOD=<frame>[,<ml>[,<metres ahead>]] | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_BOLTS_HIT_BODIES` | `engine/physics_world.cpp`, `engine/vk_engine/people/ragdoll.cpp` | VIBE_TEST_BOLTS_HIT_BODIES=1: as it was - a bolt's own body strikes the parts. To show the fault. | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_TEST_BOMB` | `engine/vk_engine/fx.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_BOOM` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/game_loop_test.cpp` |  |  |
| `VIBE_TEST_BREAK` | `engine/vk_engine/places/roadside_break.cpp` |  | The race track dressed: loose things, hoardings, half-width ramps (2026-12-06) |
| `VIBE_TEST_BROADPHASE` | `engine/vk_engine/core/game_loop.cpp` |  |  |
| `VIBE_TEST_BURNOUT` | `engine/vk_engine/jeep.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_CAR` | `engine/vk_engine/jeep.cpp` | tests: which one is simulated first | Cars: more than one, marks, smoke, the driver (2026-11-22) |
| `VIBE_TEST_CARRY` | `engine/vk_engine/core/game_loop.cpp`, `engine/vk_engine/game_loop_test.cpp` | VIBE_TEST_RACE=run/quick/results/wreck/armed: a race at the dirt track run by hooks (places/race_game.cpp); the camera's hold is off with it (and off with VI... | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_TEST_CAR_BLAST` | `engine/vk_engine/car_damage.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CAR_CRASH` | `engine/vk_engine/jeep.cpp` |  | Cars strike cars; traffic that follows and overtakes; the military police (2026-11-25, night) |
| `VIBE_TEST_CAR_DROP` | `engine/vk_engine/jeep.cpp` |  | Car damage where the blow lands (2026-11-27, late: "only doors fall off") |
| `VIBE_TEST_CAR_ECHO` | `engine/vk_engine/jeep.cpp` |  | Cars: drawn between physics steps, and on the network (2026-11-23, night) |
| `VIBE_TEST_CAR_GLASS` | `engine/vk_engine/car_damage.cpp` |  |  |
| `VIBE_TEST_CAR_HIT` | `engine/vk_engine/car_hits.cpp` |  | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_TEST_CAR_HITS` | `engine/vk_engine/car_damage.cpp` |  | Working on it |
| `VIBE_TEST_CAR_KILL` | `engine/vk_engine/npc_world.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CAR_NPC_HIT` | `engine/vk_engine/car_damage.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CAR_PICK` | `engine/vk_engine/jeep.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CAR_ROW` | `engine/vk_engine/jeep.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CAR_RUN` | `engine/vk_engine/car_hits.cpp` |  | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_TEST_CAR_SHOOT` | `engine/vk_engine/car_shot.cpp` | VIBE_TEST_CAR_SHOOT=<car>,<frame>,<what>,<n>: real laser shots from the eye, 8 frames apart | Small things (2026-11-22) |
| `VIBE_TEST_CAR_SLAM` | `engine/vk_engine/jeep.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CAR_SNOW` | `engine/vk_engine/jeep.cpp` | tests: the share of its snow the driven car starts with | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_TEST_CAR_WALL` | `engine/vk_engine/car_damage.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CAR_WHEEL` | `engine/vk_engine/car_damage.cpp` |  |  |
| `VIBE_TEST_CAR_WORK` | `engine/vk_engine/jeep.cpp` |  | Every road vehicle can be driven (2026-12-01) |
| `VIBE_TEST_CHUTE` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/fx.cpp` | Test hook: VIBE_TEST_CHUTE=1 hangs an opened parachute bomb in front of the camera. |  |
| `VIBE_TEST_COCKPIT_LOOK` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_COCKPIT_LOOK=<yaw>,<pitch>: the head turned that far, radians - a passenger looking out of the side: captures |  |
| `VIBE_TEST_COLD_COMPILE` | `engine/vk_pipelines.cpp` |  | First start: shaders compile while you play |
| `VIBE_TEST_COMPILE_NOTICE` | `engine/vk_engine/loader_screen.cpp` |  | First start: shaders compile while you play |
| `VIBE_TEST_CPU_CHECK` | `cpu_check.cpp` |  | Build setup: a daily build and a ship build; Vulkan 1.4 (2026-12-03) |
| `VIBE_TEST_CPU_CHECK_QUIET` | `cpu_check.cpp` |  | Build setup: a daily build and a ship build; Vulkan 1.4 (2026-12-03) |
| `VIBE_TEST_CRASH` | `engine/vk_engine/jeep.cpp` | the staged crashes say what happened | Cars against cars: shoves, pushes, the race's cars; what is behind a piece (2026-12-09) |
| `VIBE_TEST_CRASHFX` | `engine/vk_engine/car_crashfx.cpp` | VIBE_TEST_CRASHFX="<s>:<what>;...": crashes staged on the simulated car by the seconds at the wheel - wheel<w>, roof, roll, crack<w>, smash<w>, engine, fire,... | Crash spectacle: wheels off, glass, sparks, engine fires (2026-12-05) |
| `VIBE_TEST_CRATER` | `engine/vk_engine/terrain/regions.cpp` | VIBE_TEST_CRATER=<frame>,<x>,<z>[,<size>]: a bomb's hole at that place of the chart at that frame (tests). | World sound and live engines (2026-11-30) |
| `VIBE_TEST_CRAWL` | `engine/vk_engine/core/settings.cpp`, `game/player.cpp` | capture hook | Working on it |
| `VIBE_TEST_CROWD_KILL` | `engine/vk_engine/npc_world.cpp` | VIBE_TEST_CROWD_KILL | The crowd: running from shots, hiding, gathering round a body (2026-12-01) |
| `VIBE_TEST_DANCE` | `engine/vk_engine/npc_world.cpp` | VIBE_TEST_DANCE=<clip>: every dancer dances that one (each at his own beat into it: captures) | Fourth pass (2026-12-07): dance clips on the beat, groups that talk |
| `VIBE_TEST_DEBRIS` | `engine/vk_engine/terrain/ground_fx.cpp` | .z: VIBE_TEST_DEBRIS=1 draws the small debris magenta - scatter.frag | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_TEST_DECALS` | `engine/vk_engine/render/gpu_decals.cpp` |  | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_TEST_DOLLY` | `engine/vk_engine/game_loop_test.cpp` |  | Small coordinates everywhere (2026-11-22) |
| `VIBE_TEST_DOLLY_GROUND` | `engine/vk_engine/game_loop_test.cpp` | VIBE_TEST_DOLLY_GROUND=<m>: ... with the eye kept that high over the ground the CPU knows (a drive along a line) | Texture streaming |
| `VIBE_TEST_DONUT` | `engine/vk_engine/jeep.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_DOOR` | `engine/vk_engine/places/doors.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_TEST_DOOR_AGAIN` | `engine/vk_engine/places/doors.cpp` | VIBE_TEST_DOOR_AGAIN=<seconds>: the same key once more then - a door opened and shut again, the light of a room after | A closed room is dark (2026-12-07, agent "indoor") |
| `VIBE_TEST_DOOR_AT` | `engine/vk_engine/places/doors.cpp` |  | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_TEST_DOOR_HOLD` | `engine/vk_engine/places/doors.cpp` | VIBE_TEST_DOOR_HOLD=1: no door shuts itself - a closer's door stays open for a picture | Doors, asphalt on a mesh, feet on the drawn land (2026-12-04) |
| `VIBE_TEST_DRIVE` | `engine/vk_engine/jeep.cpp` |  | Working on it |
| `VIBE_TEST_DYING_BUILD0` | `engine/vk_engine/npc_world.cpp` |  | Animation round 3 (2026-12-09, agent "anim3"): an arm that snapped under a table, shot people "flying", the player in a talk |
| `VIBE_TEST_EDIT` | `engine/vk_engine/core/game_loop.cpp`, `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/settings_types.h` | VIBE_EDITOR=1: the world editor (E, "Terrain Edit" tab) for a developer | Working on it |
| `VIBE_TEST_ENGINE_SMOKE` | `engine/vk_engine/car_smoke.cpp` | VIBE_TEST_ENGINE_SMOKE=<health 0..1>[,<frame>:<health>...]: the driven car's engine smokes as at that health (0.6 pale, 0.3 grey, 0.05 a black column); from ... | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_ENTER` | `engine/vk_engine/jeep.cpp` |  | Every road vehicle can be driven (2026-12-01) |
| `VIBE_TEST_ENTER_SHOT` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_ENTER_SHOT=<path.png>: (VIBE_TEST_ENTER=police) a picture 20 frames after Use was pressed at the police car |  |
| `VIBE_TEST_ENTRY_AT` | `engine/vk_engine/car_entry.cpp` |  | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_TEST_ENTRY_CAM` | `engine/vk_engine/car_entry.cpp`, `engine/vk_engine/player_body.cpp` | VIBE_TEST_ENTRY_CAM: from outside, at a place in the car's frame, at the body's middle | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_TEST_ENTRY_SIDE` | `engine/vk_engine/car_entry.cpp` |  | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_TEST_FG_AUTO_OFF` | `engine/vk_engine/render/frame.cpp` |  | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_TEST_FG_TEARDOWN` | `engine/vk_engine.cpp` |  | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_TEST_FILL` | `engine/vk_engine/people/security_world.cpp` |  | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_TEST_FIRE` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/core/game_loop.cpp`, `engine/vk_engine/core/settings.cpp` +1 | VIBE_TEST_FIRE=<n > 1>: one single shot at frame n instead. | Working on it |
| `VIBE_TEST_FISH` | `engine/vk_engine/nature/plant_gpu.cpp` |  | The sea's shore and life: seaweed, the tidal zone, the strand line, gulls, fish (2026-12-01) |
| `VIBE_TEST_FLARE` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/vehicles/aa.cpp` | Test hook: VIBE_TEST_FLARE=1 dumps a flare string ahead of the camera. |  |
| `VIBE_TEST_FLASHLIGHT` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/player/flashlight.cpp` |  |  |
| `VIBE_TEST_FLASHSIDE` | `engine/vk_engine/player/flashlight.cpp` | Test hook: VIBE_TEST_FLASHSIDE=<m> moves the lamp that far to the right (shadow check). |  |
| `VIBE_TEST_FLASHVIEW` | `engine/vk_engine/player/flashlight.cpp` | Test hook: VIBE_TEST_FLASHVIEW=<deg> holds the lamp in front of the eye, turned by that angle (model inspection). |  |
| `VIBE_TEST_FLIGHT` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/game_loop_test.cpp` |  | Leaving the planet (state: 2026-11-18) |
| `VIBE_TEST_FLOAT_BOX` | `engine/vk_engine/water/water_fx.cpp` |  |  |
| `VIBE_TEST_FLOAT_STONE` | `engine/vk_engine/water/water_fx.cpp` |  |  |
| `VIBE_TEST_FLY` | `engine/vk_engine/game_loop_test.cpp` | VIBE_TEST_FLY=<degrees up>: from frame 60 the fly key is pressed once and forward held, the view that many degrees above level - the player's own free flight... | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_TEST_FOCUS_AT` | `engine/vk_engine/render/frame.cpp` |  | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_TEST_FOLIAGE` | `engine/vk_engine/core/settings.cpp` | VIBE_TEST_FOLIAGE=<0..4>, VIBE_TEST_SHADOWS=<0..2>: a level, whatever the file says - measurements | Round of 2026-11-22, evening: car park, bridge, lights, screens, quality levels |
| `VIBE_TEST_FOOTPRINTS` | `engine/vk_engine/render/environment.cpp` | VIBE_TEST_FOOTPRINTS=1: a trail of prints straight ahead of the player (captures). |  |
| `VIBE_TEST_GFX` | `engine/vk_engine/core/gfx_quality.cpp` |  | Graphics quality rows (2026-11-23) |
| `VIBE_TEST_GFX_SEQ` | `engine/vk_engine/core/gfx_quality.cpp` |  | Graphics quality rows (2026-11-23) |
| `VIBE_TEST_GLARE_OLD` | `engine/vk_engine/car_lamps.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_GLASS_BLAST` | `engine/vk_engine/render/glass.cpp` |  | Breakable glass, and the lenses of the sights (2026-11-26) |
| `VIBE_TEST_GLASS_BREAK` | `engine/vk_engine/render/glass.cpp` |  | Breakable glass, and the lenses of the sights (2026-11-26) |
| `VIBE_TEST_GLASS_SHOTS` | `engine/vk_engine/render/glass.cpp` |  | Breakable glass, and the lenses of the sights (2026-11-26) |
| `VIBE_TEST_GLOW_OLD` | `engine/vk_engine/fx.cpp`, `engine/vk_engine/jeep.cpp`, `engine/vk_engine/places/castle_mesh.cpp` | before. VIBE_TEST_GLOW_OLD=1: as it was. | Post effects after the reference game (2026-11-26) |
| `VIBE_TEST_GO_POLICE` | `engine/vk_engine/people/wanted_world.cpp` |  |  |
| `VIBE_TEST_GPU_MAP` | `engine/vk_engine.cpp` | VIBE_TEST_GPU_MAP=<frame>: the fault dump's address lookup tried on a live and a destroyed buffer (mem_log.cpp) | The second machine (AMD): revalidation and the checklist (2026-12-04) |
| `VIBE_TEST_GRIP` | `engine/vk_engine/player_body.cpp` | VIBE_TEST_GRIP=<frame>: held hands are kept on their grips only from that frame on (before / after pictures in one run, with VIBE_SHOT_SEQ) | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_TEST_GROUND` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/game_loop_test.cpp` |  | Leaving the planet (state: 2026-11-18) |
| `VIBE_TEST_GROUND_RELIEF` | `engine/vk_engine/core/descriptors.cpp` | VIBE_TEST_GROUND_RELIEF=1: the open ground's features in false colours - worn earth yellow, dried mud blue, cracks dark blue, mole hills / burrows magenta, o... | The open ground close up: hummocks, cracks, holes, outcrops (2026-12-12, agent "ground") |
| `VIBE_TEST_GROUND_SUN` | `engine/vk_engine/render/ground_sun.cpp` |  | The sun's shadows: where the rays' time is (2026-11-24) |
| `VIBE_TEST_GROUND_VT` | `engine/vk_engine/terrain/terrain_bake.cpp` | VIBE_TEST_GROUND_VT=1: the far levels are baked tinted magenta, to see where they are read | Levels of detail and shader builds |
| `VIBE_TEST_GUNSFX` | `engine/vk_engine/player/gun_audio.cpp` | VIBE_TEST_GUNSFX=<frame>: the gunshot demonstration from that frame - bursts at 10, 80 and 400 m from where the player stands, then (VIBE_TEST_GUNSFX_HILLS=<... | Weapon sounds: gunshots by distance and surroundings, bullets going past (2026-12-11, agent "gunsfx") |
| `VIBE_TEST_GUNSFX_HILLS` | `engine/vk_engine/player/gun_audio.cpp` | VIBE_TEST_GUNSFX_HILLS=<x>,<z>[,<yaw>]: where the demonstration's hills part is heard | Weapon sounds: gunshots by distance and surroundings, bullets going past (2026-12-11, agent "gunsfx") |
| `VIBE_TEST_GUNSFX_OPEN` | `engine/vk_engine/player/gun_audio.cpp` | VIBE_TEST_GUNSFX_OPEN=<x>,<z>[,<yaw>]: where the demonstration's first part (open land) is heard | Weapon sounds: gunshots by distance and surroundings, bullets going past (2026-12-11, agent "gunsfx") |
| `VIBE_TEST_HIDE` | `engine/window.cpp` | VIBE_TEST_HIDE=1 keeps it out of sight: never shown; it keeps its size, so the picture is drawn as always. | Defects of the picture tour, second half (2026-12-10, agent "tourB") |
| `VIBE_TEST_HIGHWAY_RIDE` | `engine/vk_engine/places/highway_furniture.cpp` |  | Levels of detail and shader builds |
| `VIBE_TEST_HIT_BURST` | `engine/vk_engine/car_hits.cpp` |  | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_TEST_HIT_SHOT` | `engine/vk_engine/car_hits.cpp` |  | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_TEST_HOLD` | `engine/vk_engine/core/descriptors.cpp`, `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/game_loop_test.cpp` +2 | VIBE_TEST_RACE=run/quick/results/wreck/armed: a race at the dirt track run by hooks (places/race_game.cpp); the camera's hold is off with it (and off with VI... | Working on it |
| `VIBE_TEST_HUD_BAR` | `engine/vk_engine/ui/ui_gamehud.cpp` | VIBE_TEST_HUD_BAR=1: the weapon bar never fades (pictures) | The HUD's look (2026-12-07) |
| `VIBE_TEST_HUD_MODE` | `engine/vk_engine/ui/ui_hud.cpp` |  | "I want to change ..." -> open this |
| `VIBE_TEST_INCIDENT` | `engine/vk_engine/people/security_world.cpp` | VIBE_TEST_INCIDENT=<frame>,<kind>,<x>,<z>[,<severity>] | World sound and live engines (2026-11-30) |
| `VIBE_TEST_INCIDENT_NEAR_POLICE` | `engine/vk_engine/people/security_world.cpp` | VIBE_TEST_INCIDENT_NEAR_POLICE=<frame>,<kind>[,<ahead m>,<aside m>[,<severity>]]: an incident just ahead of the first police unit | People: shot bodies that flew, empty hands, a bed, the officer at a scene (2026-12-05, protocol 35) |
| `VIBE_TEST_JEEP` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/car_crashfx.cpp` | VIBE_TEST_JEEP=<throttle>[,<steer>]: drives itself (tests). | Working on it |
| `VIBE_TEST_JEEP_AT` | `engine/vk_engine/jeep.cpp` | "<x>,<z>[,<yaw>]": somewhere else (tests) | The jeep (2026-11-22) |
| `VIBE_TEST_JEEP_CAM_AT` | `engine/vk_engine/jeep.cpp` | [marks2 2026-12-05] VIBE_TEST_JEEP_CAM_AT=<x>,<y>,<z>,<yaw>,<pitch>: while the car stands (after its test route), the view stands there (world, radians - tes... | People: shot bodies that flew, empty hands, a bed, the officer at a scene (2026-12-05, protocol 35) |
| `VIBE_TEST_JEEP_DRONE` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_JEEP_DRONE="[w]<frame>:<yaw>,<pitch>,<distance>[,<height>];...": a drone that follows the driven car, from key to key (video captures) |  |
| `VIBE_TEST_JEEP_FLIP` | `engine/vk_engine/jeep.cpp` |  | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_TEST_JEEP_LIFT` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_JEEP_LIFT=<s>: after <s> seconds at the wheel, the foot off the throttle (tests: the change up on lifting off). | The cage car, fifth round: seams, dents from the physics, tripping, smoke (2026-11-27) |
| `VIBE_TEST_JEEP_LIGHTS` | `engine/vk_engine/jeep.cpp` | tests: the head lights on | Cars, 2026-11-27: burnout, speed in the view, the seat view, the chase view in a roll, handling, NPC cars on the ground, snow, head lights by day |
| `VIBE_TEST_JEEP_ORBIT` | `engine/vk_engine/jeep.cpp` | the boost: the view falls back 0.7 m as it comes in - 2026-12-03 | Cars: more than one, marks, smoke, the driver (2026-11-22) |
| `VIBE_TEST_JEEP_PERF` | `engine/vk_engine/jeep.cpp` | on open ground: only up to 60, and a second there - the room is the apron's | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_TEST_JEEP_RAW` | `engine/vk_engine/jeep.cpp` | tests: as it was, the last step's place | Cars: drawn between physics steps, and on the network (2026-11-23, night) |
| `VIBE_TEST_JEEP_RUN` | `engine/vk_engine/jeep.cpp` |  | Cars, the round of 2026-12-04: who sits in a car, calipers, brake lamps, lorries that steer |
| `VIBE_TEST_JEEP_SKID` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_JEEP_SKID=<s>: after <s> seconds at the wheel, full lock and the handbrake (tests). | Cars: more than one, marks, smoke, the driver (2026-11-22) |
| `VIBE_TEST_JEEP_STEPS` | `engine/vk_engine/jeep.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_TEST_JEEP_TURBO` | `engine/vk_engine/jeep.cpp` | tests: held all the time | Cars: the dial, turbo, a passenger, street lamps (2026-11-23, night 2) |
| `VIBE_TEST_JEEP_TURN` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_JEEP_TURN=<s>: after <s> seconds at the wheel, full lock, the throttle held (tests: how hard it corners). | Tyres and handling (2026-11-22, late) |
| `VIBE_TEST_JEEP_VIEW` | `engine/vk_engine/jeep.cpp` | tests: which view; "<s>:<view>,<s>:<view>,...": by the seconds at the wheel - carsnd 2026-12-12 | The driven car's voice: cabin, shifts, limiter, pops, start and stop, the road, the echo (2026-12-12, agent "carsnd") |
| `VIBE_TEST_JET_PASS` | `engine/vk_engine/vehicles/spacejets.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_JUKE_SKIP` | `engine/vk_engine/places/station_detail.cpp` |  | Fine detail and music (2026-12-03) |
| `VIBE_TEST_KELP` | `engine/vk_engine/nature/plant_gpu.cpp` | VIBE_TEST_KELP=1: kelp on any bed of its depth (not only rock) - a kelp forest to look at | The sea's shore and life: seaweed, the tidal zone, the strand line, gulls, fish (2026-12-01) |
| `VIBE_TEST_KEYS` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_KEYS="<s>:<keys>;...": the player's own keys by the clock (W S A D, H handbrake, B boost), through the keyboard's own path | `src/engine/vk_engine/` by topic |
| `VIBE_TEST_KNOCK` | `engine/vk_engine/places/roadside_break.cpp` | VIBE_TEST_KNOCK=<frame>[,<km/h>]: the nearest lamp and sign knocked over as by a car (a still test) | What breaks beside the road: signs, lamps, posts, the track's boards and bales (2026-12-04) |
| `VIBE_TEST_LAMPS` | `engine/vk_engine/car_lamps.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_LAMP_STILL` | `engine/vk_engine/render/lights.cpp` |  | Post effects after the reference game (2026-11-26) |
| `VIBE_TEST_LAND` | `engine/vk_engine/car_damage.cpp` | <frame>,<what>,<km/h>[;<what>,<km/h>...]: the driven car off the race track's kicker / table, or dropped (drop<h>, nose<h>, side<h>), its landing logged | Landings: what a jump costs (2026-12-05) |
| `VIBE_TEST_LIGHTNING` | `engine/vk_engine/render/environment.cpp` | VIBE_TEST_LIGHTNING=1: a strike every ~0.7 s, 500 m straight ahead (captures). | Working on it |
| `VIBE_TEST_LOADER_HOLD` | `engine/vk_engine/loader_screen.cpp` |  | The loading screen (2026-12-03) |
| `VIBE_TEST_LOOK_CAM` | `engine/vk_engine/npc_world.cpp` | VIBE_TEST_LOOK_CAM=1: everybody near keeps looking at the camera (eye and face captures) | People who look like people; what people carry (2026-11-27) |
| `VIBE_TEST_LSD` | `engine/vk_engine/terrain/ground_fx.cpp` | .w: VIBE_TEST_LSD=1 shows what the capture covers, magenta, at every distance | The ground and the objects on it: paste, far colour, decals, debris (2026-11-26) |
| `VIBE_TEST_MAP` | `engine/vk_engine/ui/ui_map.cpp` | VIBE_TEST_MAP=<metres a pixel>[,x,z]: the full map open at frame 5 (at x, z; else where the player is) | The HUD's look (2026-12-07) |
| `VIBE_TEST_MBRICKS` | `engine/vk_engine/player/mbricks_player.cpp` | VIBE_TEST_MBRICKS=<frame>: the scripted walk / turn / stop / turn on the spot / sit, passes alternating motion matching and MotionBricks (player/mbricks_play... | `src/engine/vk_engine/` by topic |
| `VIBE_TEST_MBRICKS2` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/player/mbricks_player.cpp` | VIBE_TEST_RACE=run/quick/results/wreck/armed: a race at the dirt track run by hooks (places/race_game.cpp); the camera's hold is off with it (and off with VI... | `src/engine/vk_engine/` by topic |
| `VIBE_TEST_MEDIC` | `engine/vk_engine/people/medic_world.cpp` |  | The hospital and the ambulances (2026-12-01) |
| `VIBE_TEST_MENU` | `engine/vk_engine/ui/ui_menu.cpp`, `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/ui/ui_pause.cpp` | Test hook: VIBE_TEST_MENU=controls opens the pause menu on this tab (captures). | Working on it |
| `VIBE_TEST_MIRAGE` | `engine/vk_engine/render/lens_fx.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_MOONLOG` | `engine/vk_engine/render/environment.cpp` |  |  |
| `VIBE_TEST_MOON_SIZE` | `engine/vk_engine/render/lens_fx.cpp` | tests: a bigger disc to see its phase | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_MOVE` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/game_loop_test.cpp` |  |  |
| `VIBE_TEST_NEAR_CHART` | `engine/vk_engine/places/rocket.cpp` | VIBE_TEST_NEAR_CHART=1: leave home's chart 3 km out already (the same place in both kinds of chart, for comparing). | Small coordinates everywhere (2026-11-22) |
| `VIBE_TEST_NF_REBAKE` | `engine/vk_engine/nature/veg_stream.cpp` | VIBE_TEST_NF_REBAKE=1: bake again every few seconds (the in-frame upload path, without having to move). | Leaving the planet (state: 2026-11-18) |
| `VIBE_TEST_NO_CLOSE` | `engine/window.cpp` |  | Round 2 (2026-12-03, protocols 27 to 29): seen with two instances, more in the server module, the level in a file |
| `VIBE_TEST_NO_LAMP_SHADOW` | `engine/vk_engine/render/lights.cpp` | 1: no light of the list casts a shadow ray (to measure what the lamps' shadow rays cost) | The visibility pass (2026-12-05): shadow and occlusion rays before the lighting, by tiles, at the quarter rate |
| `VIBE_TEST_NO_UPSCALER` | `engine/vk_engine/core/setup.cpp` | VIBE_TEST_NO_UPSCALER=1: as an exe built without any upscaler (the fallback: full size, plain anti-aliasing) | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_TEST_NPC_CAR` | `engine/vk_engine/jeep.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_TEST_NPC_HOLD` | `engine/vk_engine/npc_world.cpp` | VIBE_TEST_NPC_HOLD=<frame>,<frame>..: the NPCs' weapon hold as before 2026-12-10 until the first frame, the new one until the next, and so on (before / after... | Officers who look like officers; the NPCs' weapon hold (2026-12-10, agent "cops") |
| `VIBE_TEST_NPC_KILL` | `engine/vk_engine/npc_world.cpp` |  | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_TEST_NPC_PISTOL` | `engine/vk_engine/npc_world.cpp` | VIBE_TEST_NPC_PISTOL=1: every armed person holds the service pistol (pictures of the two-hand hold on a guard at his post) | People's kit leftovers: a police cap, pilots, women workers, the service pistol, the hero's wrist (2026-12-10, agent "kit") |
| `VIBE_TEST_NPC_SHOOT` | `engine/vk_engine/core/game_loop.cpp`, `engine/vk_engine/people/npc_hits.cpp` |  | Ragdolls (`vk_engine/people/ragdoll.cpp`, `PhysicsWorld::add_ragdoll`) |
| `VIBE_TEST_OBJECTS` | `engine/vk_engine/places/objects.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_OBJECTS_R` | `engine/vk_engine/places/objects.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_OLD_KNOCK` | `engine/vk_engine/people/ragdoll.cpp` | body along. VIBE_TEST_OLD_KNOCK=1: as it was, to show the fault.) | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_TEST_PAD` | `engine/window.cpp`, `engine/vk_engine/jeep.cpp`, `engine/vk_engine/player/aim_assist.cpp` +1 | the synthetic controller's test: what the car made of it - window.cpp | People: shot bodies that flew, empty hands, a bed, the officer at a scene (2026-12-05, protocol 35) |
| `VIBE_TEST_PAD_LIGHTS_THROUGH` | `engine/vk_engine/fx.cpp` | tests: as it was | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_TEST_PAINT_GLOSS` | `engine/vk_engine/jeep.cpp` | none matte | Cars: more than one, marks, smoke, the driver (2026-11-22) |
| `VIBE_TEST_PAINT_MATTE` | `engine/vk_engine/jeep.cpp` | every NPC car matte: a test view | Cars: more than one, marks, smoke, the driver (2026-11-22) |
| `VIBE_TEST_PAN` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/game_loop_test.cpp` | VIBE_TEST_PAN=<rad/s>: steady yaw pan (motion artefact captures). | The terrain's temporal upscaler (2026-11-24) |
| `VIBE_TEST_PARTICLES` | `engine/vk_engine/gpu_particles_gpu.cpp` |  | GPU particles (2026-12-01) |
| `VIBE_TEST_PATCH_SPLIT` | `engine/vk_engine/terrain/terrain_patches.cpp` |  | Levels of detail and shader builds |
| `VIBE_TEST_PILOT` | `engine/vk_engine/vehicles/pilot.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_PILOT_CAM` | `engine/vk_engine/vehicles/pilot.cpp` | VIBE_TEST_PILOT_CAM=n: start in camera n; set to anything else it is 1, as it was |  |
| `VIBE_TEST_PILOT_CLIMB` | `engine/vk_engine/vehicles/pilot.cpp` | VIBE_TEST_PILOT_CLIMB=<y0>,<y1>,<frames>: with VIBE_TEST_PILOT=<f>,3 the aircraft starts at height y0 and the test autopilot climbs evenly to y1 at ~90 m/s |  |
| `VIBE_TEST_PILOT_LIGHTS` | `engine/vk_engine/vehicles/pilot.cpp` |  |  |
| `VIBE_TEST_PILOT_PATH` | `engine/vk_engine/vehicles/pilot.cpp` | VIBE_TEST_PILOT_PATH=<m/s>;<h1>,<h2>,..;x,z;x,z;..: the flown aircraft does the circuit once at each height; [path] lines; the run ends after the last lap | Defects of the picture tour, second half (2026-12-10, agent "tourB") |
| `VIBE_TEST_PILOT_ROLL` | `engine/vk_engine/vehicles/pilot.cpp` | VIBE_TEST_PILOT_ROLL=<frame>,<stick>,<frames>: the test autopilot holds the roll stick over for that long |  |
| `VIBE_TEST_PLACE_ARRIVE` | `engine/vk_engine/places/package_stream.cpp` | VIBE_TEST_PLACE_ARRIVE=<frame>:<folder>: at that frame the place package in that folder arrives as a server's would - its ground into the level's registry, t... | Step F: the packed index, lazy sidecars, colliders of their own, a package that arrives (2026-12-09, agent "pkgd") |
| `VIBE_TEST_PLAY` | `engine/vk_engine/core/game_loop.cpp`, `engine/vk_engine/game_loop_test.cpp` | VIBE_TEST_PLAY="<frame>:<keys>[,<turn>[,<pitch>]];...": a scripted player - W S A D, B sprint, J jump, F fire, R aim, 1 2 3 0 weapons, E use, T third person,... |  |
| `VIBE_TEST_RACE` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/places/race_game.cpp` | VIBE_TEST_RACE=run/quick/results/wreck/armed: a race at the dirt track run by hooks (places/race_game.cpp); the camera's hold is off with it (and off with VI... | Mini games: the start circle, and the dirt track's race with its pit and crew (2026-12-06) |
| `VIBE_TEST_RAGDOLL` | `engine/vk_engine/player_body.cpp` |  | Ragdolls (`vk_engine/people/ragdoll.cpp`, `PhysicsWorld::add_ragdoll`) |
| `VIBE_TEST_RAGDOLL_N` | `engine/vk_engine/player_body.cpp` | VIBE_TEST_RAGDOLL_N=<n> (at most 6): that many bodies in a row across the view, 2.6 m apart (a fallen body must not land on its neighbour), each shot from an... | Animation round 4 (2026-12-09, agent "anim4"): into and out of a high cab, a shot body that ended squatting |
| `VIBE_TEST_RAGDOLL_POWER` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_TEST_RAGDOLL_Y` | `engine/vk_engine/player_body.cpp` |  |  |
| `VIBE_TEST_RAIN_LENS` | `engine/vk_engine/render/lens_fx.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_REALTIME` | `engine/vk_engine.cpp`, `engine/vk_engine/player/mbricks_player.cpp` |  | `src/engine/vk_engine/` by topic |
| `VIBE_TEST_RESIT` | `npc/npc_people.cpp` | VIBE_TEST_RESIT=<s>: people on seats get up after <s> seconds and sit straight down again on the same seat (captures) | The clip audit and the cook's clean-ups (2026-12-08, agent "animpol") |
| `VIBE_TEST_RESI_WALK` | `engine/vk_engine/places/residential.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_REVERSE` | `engine/vk_engine/jeep.cpp` |  |  |
| `VIBE_TEST_RIDE` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_RIDE=1: gets in beside the first driver another machine tells of - tests | Cars: the dial, turbo, a passenger, street lamps (2026-11-23, night 2) |
| `VIBE_TEST_RIDE_AIM` | `engine/vk_engine/car_entry.cpp` |  | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_TEST_RIDE_CAM` | `engine/vk_engine/car_entry.cpp`, `engine/vk_engine/places/props.cpp`, `engine/vk_engine/player_body.cpp` | read once: this runs every frame | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_TEST_RIDE_IN` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_RIDE_IN=<car>[,<frame>]: in that car's other seat as a passenger from that frame, nobody driving it - tests: leaning out | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_TEST_RIDE_LEAN` | `engine/vk_engine/car_entry.cpp` |  | Getting in and out of a car; a passenger who shoots (2026-11-27) |
| `VIBE_TEST_RIPPLE` | `engine/vk_engine/water/water_sim.cpp` | VIBE_TEST_RIPPLE=<k>: a made-up wader circling 6 m in front of the camera | The water after the reference game, second round: one set of wave functions (2026-11-26, evening) |
| `VIBE_TEST_ROCKET` | `engine/vk_engine/places/rocket.cpp` | VIBE_TEST_ROCKET=<s>: press the button after that many seconds (captures). | Leaving the planet (state: 2026-11-18) |
| `VIBE_TEST_ROCKET_CAM` | `engine/vk_engine/places/rocket.cpp` |  | Leaving the planet (state: 2026-11-18) |
| `VIBE_TEST_ROCKET_T` | `engine/vk_engine/places/rocket.cpp` |  | Leaving the planet (state: 2026-11-18) |
| `VIBE_TEST_ROCKS` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/nature/rock_formations.cpp`, `engine/world_props.cpp` | VIBE_TEST_ROCKS=x,z: the whole kit in a row from there, along the hillside, fronts down the slope. | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_TEST_ROCK_DROP` | `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_TEST_ROCK_ROADS` | `engine/vk_engine/nature/rock_formations_gpu.cpp` |  | Rock formations: a kit made in Blender, stood by rule, pasted into the ground (2026-11-26) |
| `VIBE_TEST_ROUTE` | `engine/vk_engine/game_loop_test.cpp` |  | Loading and hiccups while moving, 2026-12-10 (agent "hitch") |
| `VIBE_TEST_RR_SEQ` | `engine/vk_engine/render/dlss.cpp` |  | Graphics quality rows (2026-11-23) |
| `VIBE_TEST_SAM` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/vehicles/aa.cpp` | Test hook: VIBE_TEST_SAM=1 makes the launchers fire as fast as they can lock. |  |
| `VIBE_TEST_SCALE_UI` | `engine/vk_engine.cpp` |  | Graphics quality rows (2026-11-23) |
| `VIBE_TEST_SEASON` | `engine/vk_engine/render/environment.cpp` | VIBE_TEST_SEASON=<frame>:<season 0..3>[:<weather type>]: set the season (and the type) at that frame - the change of season live, without the network (VIBE_T... |  |
| `VIBE_TEST_SHADE` | `engine/vk_engine/core/gfx_quality.cpp` |  | The shading test: drop-downs per part of the picture (2026-11-24) |
| `VIBE_TEST_SHADOWS` | `engine/vk_engine/core/settings.cpp` |  | Round of 2026-11-22, evening: car park, bridge, lights, screens, quality levels |
| `VIBE_TEST_SHAKE` | `engine/vk_engine/render/world_render.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_SHARK` | `engine/vk_engine/people/sharks.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_SHARK_MOOD` | `engine/vk_engine/people/sharks.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_SHARK_NEAR` | `engine/vk_engine/people/sharks.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_SHARK_PREY` | `engine/vk_engine/people/sharks.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_SHIMMER` | `engine/vk_engine/render/lens_fx.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_SHOOTDOWN` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/vehicles/spacejets.cpp` | Test hook: VIBE_TEST_SHOOTDOWN=<s> downs every jet after <s> s of flight once it is within 450 m of the camera. |  |
| `VIBE_TEST_SHOULDER` | `engine/vk_engine/player_body.cpp` | VIBE_TEST_SHOULDER=<frame>,<frame>..: the collarbones without their floor (as before 2026-12-10) until the first frame, with it until the next, and so on (be... | Shoulders at their height: the collarbones never sink to a held hand (2026-12-10, agent "shoulder") |
| `VIBE_TEST_SIMPLE` | `engine/vk_engine/core/gfx_quality.cpp` |  | "Simplest shading": a measuring mode (2026-11-24) |
| `VIBE_TEST_SIREN` | `engine/vk_engine/jeep.cpp`, `engine/vk_engine/npc_world.cpp` | tests: every police car's siren on, and it stays on | Sound in space (2026-11-25; car sound, fifth pass) |
| `VIBE_TEST_SIT` | `engine/vk_engine/player/seat.cpp` | VIBE_TEST_SIT=<frame>[,<kind>[,<x>,<z>]]: the player is put by the nearest free seat (of that kind: chair, stool, sunbed, towel; nearest x, z when given) 400... | The player on a seat: chairs, bar stools, sunbeds, towels (2026-12-10, agent "sit"; protocol 53) |
| `VIBE_TEST_SITE` | `engine/vk_engine.cpp` |  | Sites: the hand-made places (2026-11-22) |
| `VIBE_TEST_SITE_HOP` | `engine/vk_engine/places/sites.cpp` |  | Sites: the hand-made places (2026-11-22) |
| `VIBE_TEST_SIT_HOLD` | `engine/vk_engine/player/seat.cpp` | VIBE_TEST_SIT_HOLD=<frames>: with VIBE_TEST_SIT, he gets up that many frames after he is seated (300) | The player on a seat: chairs, bar stools, sunbeds, towels (2026-12-10, agent "sit"; protocol 53) |
| `VIBE_TEST_SIT_SHOTS` | `engine/vk_engine/player/seat.cpp` | VIBE_TEST_SIT_SHOTS=<tag>: pictures build/trshot/sit_<tag>_NN_<what>.png of the test's sitting down and getting up (with the HUD) | The player on a seat: chairs, bar stools, sunbeds, towels (2026-12-10, agent "sit"; protocol 53) |
| `VIBE_TEST_SIZE` | `engine/vk_engine.cpp`, `engine/vk_engine/core/descriptors.cpp`, `main.cpp` |  | Working on it |
| `VIBE_TEST_SKY_JITTER` | `engine/vk_engine/render/frame.cpp` | VIBE_TEST_SKY_JITTER=1 puts the jitter back (to compare). | Working on it |
| `VIBE_TEST_SLEEP` | `engine/vk_engine/player/sleep.cpp` | VIBE_TEST_SLEEP=<frame>: tests - beside the nearest bed, then lies down at that frame | People: shot bodies that flew, empty hands, a bed, the officer at a scene (2026-12-05, protocol 35) |
| `VIBE_TEST_SMOKE_COLD` | `engine/vk_engine/car_smoke.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_SMOKE_ENGINE` | `engine/vk_engine/car_smoke.cpp` |  | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_SMOKE_OLD` | `engine/vk_engine/jeep.cpp` | tests: as it was, to compare | Engines and gearboxes: each kind of car its own (2026-11-25) |
| `VIBE_TEST_SPEAK_SHOTS` | `engine/vk_engine/player_body.cpp` | VIBE_TEST_SPEAK_SHOTS=<tag>: while the player says a line in a talk, a picture every 9 frames - build/trshot/<tag>_speak_NN.png (60 at most) | Brows that are brows; the player's body speaks; the soldier's jaw (2026-12-10, agent "brows") |
| `VIBE_TEST_SPOT_BUY` | `engine/vk_engine/places/spotting.cpp` | VIBE_TEST_SPOT_BUY=<frame>[,<n>]: buys at the counter from that frame on, one every 30 frames (tests) | The HUD's look (2026-12-07) |
| `VIBE_TEST_STAGES` | `engine/vk_engine/player/tps.cpp` | VIBE_TEST_STAGES=<start>,<frames>:<weapon><f/t>[<orbit>][@<body>]/..: several views of the held weapon in one run (weapon, first or third person, the picture... | Human joint ranges, pops, the head's look (2026-12-08, agent "anim2") |
| `VIBE_TEST_STEP_OUT` | `engine/vk_engine/car_hits.cpp`, `engine/vk_engine/game_loop_test.cpp` | VIBE_TEST_RACE=run/quick/results/wreck/armed: a race at the dirt track run by hooks (places/race_game.cpp); the camera's hold is off with it (and off with VI... | Hit physics: bullets, cars, blasts (2026-12-03) |
| `VIBE_TEST_STRIKE` | `engine/vk_engine/core/settings.cpp`, `engine/vk_engine/fx.cpp` |  |  |
| `VIBE_TEST_SWAPCHAIN_FAIL` | `engine/vk_engine/core/setup.cpp` |  | The second machine (AMD): revalidation and the checklist (2026-12-04) |
| `VIBE_TEST_SW_WADER` | `engine/vk_engine/water/water_solver.cpp` | VIBE_TEST_SW_WADER=1: a made-up wader walking a 2 m circle 6 m in front of the camera at 1.2 m/s | The local shallow-water solver, its foam particles, spray (2026-11-26, evening) |
| `VIBE_TEST_TALK` | `engine/vk_engine/people/talk.cpp` | VIBE_TEST_TALK=<frame>: a talk begins at that frame with the nearest talkable person within 8 m (the player turned to her) | Talking to people (2026-12-07) |
| `VIBE_TEST_TALK_CLOSE` | `engine/vk_engine/people/talk.cpp` | VIBE_TEST_TALK_CLOSE=1: every line of a talk in the close-up (pictures of her mouth) | Talking to people (2026-12-07) |
| `VIBE_TEST_TALK_PICK` | `engine/vk_engine/people/talk.cpp` | VIBE_TEST_TALK_PICK=2,1: the choices taken in turn (1 = the first), 1.8 s after they show; when the list runs out, the first | Talking to people (2026-12-07) |
| `VIBE_TEST_TALK_SHOTS` | `engine/vk_engine/people/talk.cpp` | VIBE_TEST_TALK_SHOTS=<tag>: pictures build/trshot/talk_<tag>_NN_<what>.png of the talk (with its HUD); the game closes after the end | Talking to people (2026-12-07) |
| `VIBE_TEST_TALK_TWO` | `engine/vk_engine/people/talk.cpp` | VIBE_TEST_TALK_TWO=1: every line of a talk in the two-shot (her arms in the picture) | Calm talk (2026-12-08, agent "calm") |
| `VIBE_TEST_TEMP` | `engine/vk_engine/render/environment.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_TOD_JUMP` | `engine/vk_engine/render/light_port.cpp` |  | Lighting ports: techniques of the reference game's lighting (2026-11-26) |
| `VIBE_TEST_TOW` | `engine/vk_engine/places/tow_yard.cpp` | VIBE_TEST_TOW=<frame>[,<metres>]: a players' car is put in a road lane that far from the player (the tow's test) |  |
| `VIBE_TEST_TPS` | `engine/vk_engine/player/tps.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_TEST_TPS_AIM` | `engine/vk_engine/player/tps.cpp` | VIBE_TEST_TPS_AIM: twice a second. | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_TEST_TPS_LEFT` | `engine/vk_engine/player/tps.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_TEST_TPS_ORBIT` | `engine/vk_engine/player/tps.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_TEST_TPS_SHOT` | `engine/vk_engine/player/tps.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_TEST_TPS_WALK` | `engine/vk_engine/player/tps.cpp` |  | Character animation (`src/anim`, `docs/animation/`) |
| `VIBE_TEST_TRACKS` | `engine/vk_engine/render/post_fx.cpp` | VIBE_TEST_TRACKS=3: no made-up car; the soil's ruts painted red, magenta where the ground counts as soft (terrain_rm_main_light.glsl) | Post effects after the reference game (2026-11-26) |
| `VIBE_TEST_TRACKS_AHEAD` | `engine/vk_engine/render/post_fx.cpp` | VIBE_TEST_TRACKS_AHEAD=<m>: the made-up car's circle that far ahead of the camera (9; 38 puts it across the fine window's edge) | Water round (2026-12-08, agent "water"): the river's racing waves, the beach's breakers, tyre-mark relief |
| `VIBE_TEST_TRAIL_R` | `engine/vk_engine/terrain/grass_trail.cpp` | VIBE_TEST_TRAIL_R=<m>: a wider disc, to see the plants round a standing camera go down | Levels of detail and shader builds |
| `VIBE_TEST_TRAVEL` | `engine/vk_engine/places/package_stream.cpp` | VIBE_TEST_TRAVEL=<frame>:<spot>[,<frame>:<spot>..]: at each frame the player travels to that travel spot (its number in assets/world/home.travel, from 0) as ... |  |
| `VIBE_TEST_TREES` | `engine/world_props.cpp` |  | Levels of detail and shader builds |
| `VIBE_TEST_TYRES` | `engine/vk_engine/places/tyre_walls.cpp` | VIBE_TEST_TYRES=<frame>[,<km/h>[,<cam>]]: the car driven square into the tyre wall nearest the eye (cam 1: the eye put beside it) | The race track's tyre walls: loose tyres (2026-12-05, protocol 38) |
| `VIBE_TEST_USE` | `engine/vk_engine/jeep.cpp` | VIBE_TEST_USE=<frame>,<frame>: twice - in, and out again | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_VIEWS` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/player_body.cpp` | VIBE_TEST_VIEWS=<frames>:<x>,<y>,<z>,<yaw>,<pitch>/<x>,<y>,<z>,<yaw>,<pitch>/..: the held camera stands at each view in turn for <frames> frames, and the log... | The open ground close up: hummocks, cracks, holes, outcrops (2026-12-12, agent "ground") |
| `VIBE_TEST_VIEWS_SHOT` | `engine/vk_engine/game_loop_test.cpp` | VIBE_TEST_VIEWS_SHOT=<path.png>: a picture of each view, 20 frames before it ends (<path>_<n>.png) | Streams as data: small rivers into the big river (2026-12-10) |
| `VIBE_TEST_VRS_NEAR` | `engine/vk_engine/render/world_render.cpp` | tests: the distance itself | The ground's shading rate (2026-11-23, night) |
| `VIBE_TEST_WALK` | `engine/vk_engine/game_loop_test.cpp`, `engine/vk_engine/core/settings.cpp` | VIBE_TEST_WALK=run: sprinting straight on (the stairs' test: docs/ARCHITECTURE.md "Stairs"); =walk: a walk (the stick pushed 45 %: 1.8 m/s) | Remote cars: where they really are, which car it is, whose sky (2026-12-05) |
| `VIBE_TEST_WANTED` | `engine/vk_engine/people/wanted_world.cpp` | VIBE_TEST_WANTED=<frame>,<stars>: the local player's level set at that frame | Wanted: stars, the police hunt, armed people who fire (2026-12-10, agent "wanted") |
| `VIBE_TEST_WANTED_GO` | `engine/vk_engine/people/wanted_world.cpp` | VIBE_TEST_WANTED_GO=<frame>,<x>,<z>,<yaw>: the player put there at that frame | Wanted: stars, the police hunt, armed people who fire (2026-12-10, agent "wanted") |
| `VIBE_TEST_WANTED_SCENE` | `engine/vk_engine/people/wanted_world.cpp` |  |  |
| `VIBE_TEST_WATER_WIND` | `engine/vk_engine/render/environment.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_TEST_WEAPON` | `engine/vk_engine/core/game_loop.cpp` | tests: which weapon is in the hand; 3 = empty hands | People who look like people; what people carry (2026-11-27) |
| `VIBE_TEST_WEATHER_SCALE` | `engine/vk_engine/render/environment.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_WEATHER_SEQ` | `engine/vk_engine/render/environment.cpp` |  | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_WET` | `engine/vk_engine/render/environment.cpp` | VIBE_TEST_WET=<0..1>: the ground's wetness held - the puddles without waiting for the rain | Atmosphere, fog and camera weather after the reference game (2026-11-26) |
| `VIBE_TEST_WIND` | `engine/vk_engine/terrain/wind_fluid.cpp` | VIBE_TEST_WIND=<power>: a vortex about the vertical 6 m in front of the camera | Levels of detail and shader builds |
| `VIBE_TEST_WIND_MS` | `engine/smoke_volume.h` | VIBE_TEST_WIND_MS=<m/s>: the wind the SMOKE takes held at that speed, its own direction (0.3: all but still air) | The station's life, round two (2026-11-25, v0.4.0) |
| `VIBE_TEST_WX` | `engine/vk_engine/net/multiplayer.cpp` | VIBE_TEST_WX=<seconds>:<type>: pick that weather type after that many seconds (sync tests). |  |
| `VIBE_TEST_YIELD` | `engine/vk_engine/people/vehicle_space_world.cpp` |  | One space for every vehicle: no vehicle passes through another (2026-12-01) |
| `VIBE_TEST_ZONE` | `engine/vk_engine/core/game_loop.cpp`, `engine/vk_engine/core/settings.cpp` |  | Working on it |
| `VIBE_TEX_BUDGET_TEST` | `engine/texture.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_TEX_CACHE_SYNC` | `engine/tex_cache.cpp` |  | Video memory and RAM: the report, BC7 at run time, the budget (2026-12-01) |
| `VIBE_TEX_MAX_DIM` | `engine/texture.cpp` |  |  |
| `VIBE_TEX_STREAM_BUDGET` | `engine/vk_engine/core/tex_stream_gpu.cpp` |  | Texture streaming |
| `VIBE_TEX_STREAM_NO_FADE` | `engine/vk_engine/core/tex_stream_gpu.cpp` |  | Texture streaming |
| `VIBE_TEX_STREAM_TAIL` | `engine/vk_engine/core/tex_stream_gpu.cpp` |  | Texture streaming |
| `VIBE_TLAS_MAX` | `engine/vk_engine/render/rt.cpp` |  | The aircraft: exhaust and afterburner, wheels and struts, shadows (2026-11-27, night) |
| `VIBE_TOW_AWAY` | `engine/vk_engine/places/tow_yard.cpp` | VIBE_TOW_AWAY=<m>: ... with every player that far from it (default 150 m; tests) |  |
| `VIBE_TOW_LEFT` | `engine/vk_engine/places/tow_yard.cpp` | VIBE_TOW_LEFT=<s>: a players' car left in a lane is towed after that long (default 120 s; tests) |  |
| `VIBE_TP_SYNC_BOUNDS` | `engine/vk_engine/terrain/terrain_patches.cpp` | VIBE_TP_SYNC_BOUNDS=1: every box sampled on the frame thread when first looked at (the old way, to compare) | Video memory and RAM, and loading stalls (2026-12-05) |
| `VIBE_TRACE_CAR` | `npc/commute.cpp` |  | Roads, second look: turning round, police on every road, people hit, aircraft are solid (2026-12-03) |
| `VIBE_TUFTS_CPU` | `engine/vk_engine/nature/veg_zones.cpp` |  | Levels of detail and shader builds |
| `VIBE_TUFT_SYNC_UPLOAD` | `engine/vk_engine/nature/plant_gpu.cpp` | VIBE_TUFT_SYNC_UPLOAD=1: the blocking upload, as before (to compare). | Video memory and RAM, and loading stalls (2026-12-05) |
| `VIBE_TYRES_OLD` | `engine/vk_engine/places/tyre_walls.cpp` | VIBE_TYRES_OLD=1: the race track's tyre walls as the old solid pieces (no loose tyres) | The race track's tyre walls: loose tyres (2026-12-05, protocol 38) |
| `VIBE_TYRE_BRUSH` | `engine/tyre_brush.cpp` |  | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_TYRE_OLD` | `engine/tyre_brush.cpp` |  | The brush tyre and the stability helper (2026-12-04; the default since round 4) |
| `VIBE_VEG_FORCE_LOD` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_VEG_LOD_COLOURS` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_VEG_NO_EQ` | `engine/vk_engine/nature/vegetation.cpp` |  | Levels of detail and shader builds |
| `VIBE_VEG_NO_FADE` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_VEG_NO_HOME_REACH` | `engine/veg_lod.h` |  | Levels of detail and shader builds |
| `VIBE_VEG_NO_ORDER` | `engine/vk_engine/nature/vegetation.cpp` |  |  |
| `VIBE_VEG_OLD_BUCKETS` | `engine/veg_lod.h` | VIBE_VEG_OLD_BUCKETS=7: the seven ranges of the first round - without the two under the coarsest mesh | Levels of detail and shader builds |
| `VIBE_VEG_PLACE_OLD` | `engine/world_props.cpp` |  | Start-up: the timeline and what was done about it (2026-12-04) |
| `VIBE_VEG_RT_OLD_PICK` | `engine/vk_engine/render/rt.cpp` | VIBE_VEG_RT_OLD_PICK=1: every pick of the traced trees is a new list and a full build, as before 2026-12-10 (to compare) | Frame hitches on a busy machine: `tlas`, `+physics`, the traced trees (2026-12-10, agent "hitch", second part) |
| `VIBE_VEG_TRI_PX` | `engine/vk_engine/nature/vegetation.cpp` |  | World sound and live engines (2026-11-30) |
| `VIBE_VK_13` | `engine/vk_engine/core/setup.cpp` |  | Build setup: a daily build and a ship build; Vulkan 1.4 (2026-12-03) |
| `VIBE_VK_VALIDATION` | `engine/vk_engine/internal.h` |  | Working on it |
| `VIBE_WALK_OLD` | `engine/vk_engine/places/props.cpp`, `engine/vk_engine/core/game_loop.cpp` |  | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_WALK_STEP` | `engine/vk_engine/core/game_loop.cpp` |  | Walking, glass, debris, the control house's path (2026-11-27) |
| `VIBE_WANTED_GOD` | `engine/vk_engine/people/wanted_world.cpp` | VIBE_WANTED_GOD=1: the NPCs' hits are logged, not taken | Wanted: stars, the police hunt, armed people who fire (2026-12-10, agent "wanted") |
| `VIBE_WANTED_LOOK` | `engine/vk_engine/people/wanted_world.cpp` | VIBE_WANTED_LOOK=1: before each picture the view turns to the nearest unit or armed person who fires (or an officer busy at a scene) | Wanted: stars, the police hunt, armed people who fire (2026-12-10, agent "wanted") |
| `VIBE_WANTED_SHOTS` | `engine/vk_engine/people/wanted_world.cpp` | VIBE_WANTED_SHOTS=<frame>,<frame>,...: pictures P_w0.png .. at those frames | Wanted: stars, the police hunt, armed people who fire (2026-12-10, agent "wanted") |
| `VIBE_WARM_ROOMS` | `engine/vk_engine/core/descriptors.cpp` | =1: orange as before 2026-12-02 |  |
| `VIBE_WATER_GROWTH` | `engine/vk_engine/water/water_wet.cpp` |  | Materials at the water, a wider stream, the sea's projected grid (2026-11-26, night) |
| `VIBE_WINDOWED` | `engine/vk_engine.cpp` | VIBE_WINDOWED=1: a player's start as a window even when the game was left borderless | Frame time: how to measure it, and the speed settings (state: 2026-11-21) |
| `VIBE_WORKS_CAM` | `engine/vk_engine/people/works_world.cpp` |  | The road works: the depot, the repair teams (2026-12-04) |
| `VIBE_WORKS_FAST` | `engine/vk_engine/people/works_world.cpp` |  | The road works: the depot, the repair teams (2026-12-04) |
| `VIBE_WORKS_SHOTS` | `engine/vk_engine/people/works_world.cpp` |  | The road works: the depot, the repair teams (2026-12-04) |
| `VIBE_WORKS_TEAMS` | `engine/vk_engine/people/works_world.cpp` |  | The road works: the depot, the repair teams (2026-12-04) |
