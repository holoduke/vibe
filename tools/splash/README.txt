The loading screen's art: assets/loader/splash_panels.jpg (the still), splash_clips.bin (the panels
moving), splash_logo.png (the wordmark). All of it is made from the game's own pictures.

1. Take the pictures (one game copy at a time, the lock of build/trshot/run.sh; ~1.5 minutes a clip):
       bash tools/splash/capture.sh            (or: capture.sh pad river ...)
   -> build/trshot/splashclip/<name>/f.NN.ppm, 288 frames of 1280 x 720 for each clip (0.8 GB each).
   The table in capture.sh has every clip's camera and settings. No HUD and, on foot, no arms and
   no weapon in the picture: VIBE_SHOT_NO_HUD=1 VIBE_SHOT_NO_BODY=1.
2. Make the art (Blender only for its Python: numpy + OpenImageIO; ~2 minutes):
       "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/splash/make_splash.py
   -> the three files above, tools/splash/preview.jpg (the still as the loader lays it out on a 16:9
      screen), and tools/splash/src/<name>.png: the picture each panel's still was made of.
3. The captured frames can go (rm -r build/trshot/splashclip). Without them the script still makes
   the still and the wordmark from tools/splash/src/ and leaves splash_clips.bin as it is.

The panels and what takes turns in them (PANELS in make_splash.py; the first is the still):
    large   pad (the launch site, "the moon base"), fly (a flight toward the pad), plane (an aircraft
            over the coast, from behind)
    top     forest, drive (the coast highway from the driver's seat), hospital, castle
    middle  river (the fall), people (the service station's forecourt), gate (the airbase gate, dusk)
    foot    road (the coast highway and the station), night (the same by night)
A new clip: a line in capture.sh's table, an entry in PANELS (where its crop sits, zoom, ink
strength, brightness lift). A clip is 60 pictures at half the still's size (1 - 3.4 MB).

The wordmark is geometry in make_logo() - no font is used or shipped.

The loader cuts the still to the screen's shape from the middle (engine/load_progress.h cover_fit):
keep what matters inside rows 184 .. 1256 (21:9) and columns 320 .. 2240 (4:3).

Not staged yet: people walking close by, the diner's inside, an ambulance with its lights on
(they need a camera that follows somebody; the hooks here hold the camera or ride the player's car).
