The loading screen's art: assets/loader/splash_panels.jpg (the still), splash_clips.bin (the panels
moving), splash_logo.png (the title). All of it is made from the game's own pictures.

1. Take the pictures (one game copy at a time, the lock of build/trshot/run.sh; ~1.5 minutes a clip):
       bash tools/splash/capture.sh            (or: capture.sh pad river ...; SPLASH_BUILD=<name>: build_<name>\vibe.exe)
   -> build/trshot/splashclip/<name>/f.NN.ppm, 288 frames of 1280 x 720 for each clip (0.8 GB each).
   The table in capture.sh has every clip's camera and settings: held cameras, moves (VIBE_SHOT_CAM:
   orbit / dolly / path), an eye beside one of the world's people (VIBE_NPC_CAM, VIBE_NPC_CAM_MOVE), the
   player's car driven along a route (VIBE_TEST_DRIVE) seen from a view round it (VIBE_TEST_JEEP_ORBIT),
   a flown aircraft (VIBE_TEST_PILOT, VIBE_TEST_AIR), settings lines (cfg:weather_preset=5 - rain).
   No HUD and, on foot, no arms and no weapon in the picture: VIBE_SHOT_NO_HUD=1 VIBE_SHOT_NO_BODY=1.
   Not every line of the table is in the file: CLIPS in make_splash.py says which are.
2. Make the art (Blender only for its Python: numpy + OpenImageIO; ~2 minutes for the clips not made before):
       "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/splash/make_splash.py
   -> the three files above, tools/splash/preview.jpg (the still), build/trshot/splashclip/sheet.jpg
      (every clip's middle picture), tools/splash/src/<name>.png (the picture each panel's still was made of)
      and build/trshot/splashclip/<name>.clip: each clip as made (kept, so the file can be made again).
3. The captured frames can go: rm -r build/trshot/splashclip/*/ (the folders; keep the .clip files).
   A clip with neither frames nor a .clip is left out, and then the file is NOT written unless
   VIBE_SPLASH_PARTIAL=1 (so clips of an earlier capture are never dropped by accident).

THE CLIPS (2026-12-05: 33, 87 MB). One pool for all four panels: any panel plays any clip, cut to its shape
round the clip's centre of interest. Each start shuffles them (VIBE_LOADER_SEED=<n>: a fixed order); every
clip is shown once before any comes again, and two panels never show the same PLACE at once. The panels
open with the still's clips (pad, forest, river, road). In CLIPS: (name, place, centre x, y, ink, lift).
    pad      pad, fly (toward the pad), drone (a flight over it), walkback / walkfront (people walking)
    office   talk
    forest   forest
    river    river, fall (a push-in at the waterfall)
    station  road, night, people, eat (the diner), junction (a crane down to the forecourt)
    diner    bar          mart  till         airbase  aisle, gate (dusk), takeoff
    highway  drive (the seat), cartrack, ambulance (lights on, dusk), bus, rainnight (rain by night)
    busstop  busstop      air   plane, jet (afterburner)          hospital  hospital
    castle   castle, castle2 (orbit)                              track     race, race2 (bangers on the dirt track)
    hilltrack  hill (a banger on the hill track)
A clip: 40 pictures (10 a second, each the mean of six captured frames, the loop's end run into its start)
of 1120 x 630, JPEG 82: ~2.7 MB. Keep the file well under 120 MB (the release zip, GitHub's 2 GiB limit).

The title (wordmark + "Chapter 1 - The Launch") is a made picture, tools/splash/src/title.png, scaled into
assets/loader/splash_logo.png; while it is there make_splash.py leaves the logo file alone (the drawn
wordmark in make_logo() - geometry, no font - is then only for the preview).

The loader cuts the still to the screen's shape from the middle (engine/load_progress.h cover_fit):
keep what matters inside rows 184 .. 1256 (21:9) and columns 320 .. 2240 (4:3).

A picture of the loading screen as the window shows it (panels in motion, title, bar):
    VIBE_LOADER_SHOT=build/trshot/x.ppm VIBE_LOADER_LINGER=6 VIBE_LOADER_SEED=3 VIBE_TEST_SIZE=1680x720 build_<name>/vibe.exe --frames 40
(through the run lock; VIBE_LOG_LOADER=1 names each clip as it takes a panel).

Tried and left out: a banger driven into the race track's tyre wall (VIBE_TEST_TYRES) - the car did not
reach the wall in front of the held eye.
