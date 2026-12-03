#!/bin/bash
# The pictures the loading screen's art is made from: for each clip 288 consecutive frames
# (4.8 s at the fixed 60 Hz step of a --frames run) of the game itself, most from a held camera.
#   bash tools/splash/capture.sh [name ...]         (no name: all)
# -> build/trshot/splashclip/<name>/f.NN.ppm (0.8 GB a clip; make_splash.py reads them, then
#    they can go). One game copy at a time: the same lock as build/trshot/run.sh.
# VIBE_SHOT_NO_HUD and VIBE_SHOT_NO_BODY: no HUD, and on foot no arms and no weapon in the picture.
cd /c/Users/gillis/dev/quake-like
# name  x y z  yaw pitch  first-frame  hold  more settings (- : none; several with ;)
#   yaw, pitch in radians, forward = (sin yaw, ., -cos yaw). hold 1: the camera stays where it is.
#   VIBE_TEST_TOD_JUMP=<frame>:<hour> for dusk and night (without it: the fixed afternoon sun).
POSES="
pad      1400  44   940   0.738  0.22   2400 1 -
forest   1845  40   1150 -1.5708 -0.03  2400 1 -
river    821.5 36.9 403  -1.45  -0.10   2400 1 -
road     1665  47   610  -0.74  -0.03   2400 1 -
fly      1230  79   1132  0.731 -0.05   2400 1 VIBE_TEST_DOLLY=3.3,0.5,-3.7
plane    1400  44   940   0.738  0.22   2400 0 VIBE_TEST_PILOT=100,1;VIBE_TEST_PILOT_CAM=1
drive    1400  44   940   0.738  0.22   1500 0 VIBE_TEST_JEEP=0.7,9;VIBE_TEST_DRIVE=tower;VIBE_TEST_JEEP_VIEW=3
castle   170   78   260  -0.579 -0.02   2400 1 -
hospital 1715  78   3895  2.229 -0.09   2400 1 -
people   1632  43.6 575  -0.519 -0.02   2400 1 -
gate     1472  69  -416  -1.212 -0.045  2400 1 VIBE_TEST_TOD_JUMP=600:18.6
night    1660  46   600  -0.675 -0.043  2400 1 VIBE_TEST_TOD_JUMP=600:21.5
"
want="$*"
R=build/trshot/.runlock
echo "$POSES" | while read n x y z yaw pitch after hold more; do
  [ -z "$n" ] && continue
  if [ -n "$want" ] && ! echo " $want " | grep -q " $n "; then continue; fi
  sed -e "s/^player_pos_x = .*/player_pos_x = $x/" -e "s/^player_pos_y = .*/player_pos_y = $y/" \
      -e "s/^player_pos_z = .*/player_pos_z = $z/" -e "s/^player_yaw = .*/player_yaw = $yaw/" \
      -e "s/^player_pitch = .*/player_pitch = $pitch/" -e "s/^time_of_day = .*/time_of_day = 15/" \
      -e "s/^day_night_enabled = .*/day_night_enabled = 0/" -e "s/^weapons_enabled = .*/weapons_enabled = 0/" \
      build/trshot/jam2.cfg > build/trshot/splash_$n.cfg
  out=build/trshot/splashclip/$n
  rm -rf $out; mkdir -p $out
  set --
  [ "$hold" = 1 ] && set -- VIBE_TEST_HOLD=1
  [ "$more" != "-" ] && set -- "$@" $(echo "$more" | tr ';' ' ')
  until mkdir "$R" 2>/dev/null; do
    if [ -n "$(find "$R" -maxdepth 0 -mmin +12 2>/dev/null)" ]; then rmdir "$R" 2>/dev/null; continue; fi
    ping -n 6 127.0.0.1 > /dev/null
  done
  while [ -d build/trshot/.buildlock ]; do ping -n 6 127.0.0.1 > /dev/null; done
  touch "$R"
  env VIBE_CFG=build/trshot/splash_$n.cfg VIBE_NO_NET=1 VIBE_TEST_SIZE=1280x720 VIBE_SHOT_NO_HUD=1 VIBE_SHOT_NO_BODY=1 "$@" \
      build/vibe.exe --frames $((after + 400)) --screenshot $out/f --screenshot-after $after --screenshot-burst 288 \
      --log build/trshot/splash_$n.log > /dev/null 2>&1 < /dev/null
  rmdir "$R" 2>/dev/null
  echo "$n: $(ls $out | wc -l) frames"
done
