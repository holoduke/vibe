#!/bin/bash
# The pictures the loading screen's art is made from: for each clip 288 consecutive frames
# (4.8 s at the fixed 60 Hz step of a --frames run) of the game itself, most from a held camera.
#   bash tools/splash/capture.sh [name ...]         (no name: all)
# -> build/trshot/splashclip/<name>/f.NN.ppm (0.8 GB a clip; make_splash.py reads them, then
#    they can go). One game copy at a time: the same lock as build/trshot/run.sh.
# VIBE_SHOT_NO_HUD and VIBE_SHOT_NO_BODY: no HUD, and on foot no arms and no weapon in the picture.
# SPLASH_BUILD=<name>: the exe of build_<name> (bld.sh <name>) instead of buildvibe.exe.
cd /c/Users/gillis/dev/quake-like
# name  x y z  yaw pitch  first-frame  hold  more settings (- : none; several with ;)
#   yaw, pitch in radians, forward = (sin yaw, ., -cos yaw). hold 1: the camera stays where it is.
#   VIBE_TEST_TOD_JUMP=<frame>:<hour> for dusk and night (without it: the fixed afternoon sun).
#   cfg:<key>=<value> among the settings: a line of the settings file (weather_enabled=1, weather_preset=5: rain).
POSES="
pad      1400  44   940   0.738  0.22   2400 1 -
forest   1845  40   1150 -1.5708 -0.03  2400 1 -
river    821.5 36.9 403  -1.45  -0.10   2400 1 -
road     1665  47   610  -0.74  -0.03   2400 1 -
fly      1230  79   1132  0.731 -0.05   2400 1 VIBE_TEST_DOLLY=3.3,0.5,-3.7
plane    1400  44   940   0.738  0.22   2400 0 VIBE_TEST_PILOT=100,1;VIBE_TEST_PILOT_CAM=1
drive    1400  44   940   0.738  0.22   1500 0 VIBE_TEST_JEEP=0.7,9;VIBE_TEST_DRIVE=tower;VIBE_TEST_JEEP_VIEW=3
castle   170   78   260  -0.579 -0.02   2400 1 -
# ---- round 2: moves (VIBE_SHOT_CAM, game_loop_test.cpp) and people (VIBE_NPC_CAM, npc_world.cpp)
walkback 1616  43   545   0      0      2400 1 VIBE_NPC_CAM=walk,3.2,165,1.55,1.3;VIBE_NPC_FAST=6;VIBE_NPC_FAST_UNTIL=1500
walkfront 1616 43   545   0      0      2400 1 VIBE_NPC_CAM=w-walk,2.4,12,1.5,1.5;VIBE_NPC_FAST=6;VIBE_NPC_FAST_UNTIL=1500
bar      1616  43   545   0      0      2400 1 VIBE_NPC_CAM=bar,2.3,70,1.35;VIBE_NPC_CAM_MOVE=-7,0,2400;VIBE_NPC_FAST=8;VIBE_NPC_FAST_UNTIL=1800
talk     1616  43   545   0      0      2400 1 VIBE_NPC_CAM=talk,2.3,50,1.2;VIBE_NPC_CAM_MOVE=0,-0.1,2400;VIBE_NPC_FAST=8;VIBE_NPC_FAST_UNTIL=1800
eat      1616  43   545   0      0      2400 1 VIBE_NPC_CAM=eat,2.6,-55,1.35;VIBE_NPC_CAM_MOVE=6,0,2400;VIBE_NPC_FAST=8;VIBE_NPC_FAST_UNTIL=1800
till     1616  43   545   0      0      2400 1 VIBE_NPC_CAM=counter,2.8,35,1.5;VIBE_NPC_CAM_MOVE=5,0,2400;VIBE_NPC_FAST=8;VIBE_NPC_FAST_UNTIL=1800
aisle    1616  43   545   0      0      2400 1 VIBE_NPC_CAM=look,3.4,150,1.6;VIBE_NPC_CAM_MOVE=0,-0.2,2400;VIBE_NPC_FAST=8;VIBE_NPC_FAST_UNTIL=1800
cartrack 1680  44   600   0      0      2400 1 VIBE_NPC_CAM=driver,7.5,55,1.5,0.8
wheel    1680  44   600   0      0      2400 1 VIBE_NPC_CAM=driver,2.7,98,0.5,0.4
ambulance 1680 44   600   0      0      2700 1 VIBE_TEST_MEDIC=700,1,30;VIBE_NPC_CAM=car9,8.5,40,1.9,1.0;VIBE_TEST_TOD_JUMP=300:18.7
bus      1616  43   545   0      0      2400 1 VIBE_NPC_CAM=bus,10,50,2.4,1.4;VIBE_NPC_CAM_MOVE=7,0,2400
busstop  1616  43   545   0      0      2400 1 VIBE_NPC_CAM=wait,3.2,30,1.55;VIBE_NPC_CAM_MOVE=-5,0,2400;VIBE_NPC_FAST=6;VIBE_NPC_FAST_UNTIL=1500
desk     1500  37   744   0      0      2400 1 VIBE_NPC_CAM=desk,2.5,55,1.35;VIBE_NPC_CAM_MOVE=-6,0,2400;VIBE_NPC_FAST=8;VIBE_NPC_FAST_UNTIL=1800
tech     1500  37   830   0      0      2400 1 VIBE_NPC_CAM=tech,3.6,40,1.5;VIBE_NPC_CAM_MOVE=10,0,2400
tipper   -420  93   390   0      0      2400 1 VIBE_NPC_CAM=car10,10,45,2.6,1.4
nightcar 1680  44   600   0      0      2400 1 VIBE_NPC_CAM=driver,7,20,1.2,0.8;VIBE_TEST_TOD_JUMP=300:22
sideseat 1400  44   940   0.738  0.22   1500 0 VIBE_TEST_JEEP=0.7,9;VIBE_TEST_DRIVE=tower;VIBE_TEST_JEEP_VIEW=3;VIBE_TEST_COCKPIT_LOOK=1.15,-0.05
bonnet   1400  44   940   0.738  0.22   1500 0 VIBE_TEST_JEEP=0.7,9;VIBE_TEST_DRIVE=tower;VIBE_TEST_JEEP_VIEW=0;VIBE_TEST_JEEP_ORBIT=2.5,0.05,5.5
takeoff  1400  44   940   0.738  0.22   700  0 VIBE_TEST_PILOT=100,1;VIBE_TEST_PILOT_CAM=2
cockpit  1400  44   940   0.738  0.22   2000 0 VIBE_TEST_PILOT=100,1;VIBE_TEST_PILOT_CAM=0
junction 1700  110  640  -0.6   -0.6    2400 1 VIBE_SHOT_CAM=dolly,2400,4.8,1700,110,640,1676,58,592,1652,42,552
castle2  0     80   90    0      0      2400 1 VIBE_SHOT_CAM=orbit,2400,0,48,0,95,30,20,5
fall     825   37.5 402.5 -1.45 -0.10   2400 1 VIBE_SHOT_CAM=dolly,2400,4.8,825,37.5,402.5,817.5,36.7,403.5
floor    1795  40   1150 -1.5708 -0.02  2400 1 VIBE_TEST_DOLLY=-1.2,0,0.25;VIBE_TEST_DOLLY_GROUND=0.5
drone    1380  60   930   0      0      2400 1 VIBE_SHOT_CAM=path,2400,4.8,1380,60,930,1440,52,880,1490,60,800,1530,75,740
topdown  1678  120  640   0     -1.45   2400 1 VIBE_SHOT_CAM=dolly,2400,4.8,1678,120,640,1678,120,570
hospital2 1799 100  4080  0      0      2400 1 VIBE_SHOT_CAM=orbit,2400,1799,75,3960,120,25,200,5
street   1822  69   2682  1.5708 -0.03  2400 1 VIBE_TEST_DOLLY=1.0,0,0;VIBE_TEST_DOLLY_GROUND=1.7
hangar   1150  68.2 -580  0      0      2400 1 VIBE_SHOT_CAM=dolly,2400,4.8,1150,68.2,-580,1162,68.2,-585,1190,68.5,-600
soldier  1560  37   900   1.5708 0      600  0 VIBE_TEST_TPS=1;VIBE_TEST_TPS_WALK=f,200;VIBE_TEST_TPS_ORBIT=75
shark    1960  23.5 900   1.5708 -0.2   2400 1 VIBE_TEST_SHARK_NEAR=14;VIBE_TEST_SHARK_MOOD=surface
# ---- round 3 (2026-12-05): the race track, the hill track, the jet, rain by night
#   bangers: VIBE_TEST_CAR=18 is the first banger (the cars' order in jeep.cpp init_jeep: the jeep, 17 others, then the bangers)
race     1346  76   2335  0      0      1500 0 VIBE_TEST_CAR=18;VIBE_TEST_JEEP=0.7,9;VIBE_TEST_DRIVE=track:2:16;VIBE_TEST_JEEP_VIEW=0;VIBE_TEST_JEEP_ORBIT=2.6,0.10,7.5,0.22
race2    1346  76   2335  0      0      1150 0 VIBE_TEST_CAR=20;VIBE_TEST_JEEP=0.7,9;VIBE_TEST_DRIVE=track:2:16;VIBE_TEST_JEEP_VIEW=0;VIBE_TEST_JEEP_ORBIT=3.5,0.05,6.5
hill     170   78   260  -0.579 -0.02   1300 0 VIBE_TEST_CAR=19;VIBE_TEST_JEEP=0.45,9;VIBE_TEST_DRIVE=hill;VIBE_TEST_JEEP_VIEW=0;VIBE_TEST_JEEP_ORBIT=0.7,0.16,7,-0.18
jet      1400  44   940   0.738  0.22   2380 0 VIBE_TEST_PILOT=100,1;VIBE_TEST_PILOT_CAM=1;VIBE_TEST_AIR=2370:a8,2440:f,2540:f,2620:f
rainnight 1400 44   940   0.738  0.22   1500 0 VIBE_TEST_JEEP=0.7,9;VIBE_TEST_DRIVE=tower;VIBE_TEST_JEEP_VIEW=0;VIBE_TEST_TOD_JUMP=300:22.5;cfg:weather_enabled=1;cfg:weather_preset=5
gate2    1452  68.6 -421 -1.212 -0.04   2400 1 -
hospital 1715  78   3895  2.229 -0.09   2400 1 -
people   1632  43.6 575  -0.519 -0.02   2400 1 -
gate     1472  69  -416  -1.212 -0.045  2400 1 VIBE_TEST_TOD_JUMP=600:18.6
night    1660  46   600  -0.675 -0.043  2400 1 VIBE_TEST_TOD_JUMP=600:21.5
"
want="$*"
R=build/trshot/.runlock
B=${SPLASH_BUILD:+build_$SPLASH_BUILD}; B=${B:-build}
BL=build/trshot/.buildlock${SPLASH_BUILD:+_$SPLASH_BUILD}
echo "$POSES" | while read n x y z yaw pitch after hold more; do
  [ -z "$n" ] && continue
  case "$n" in "#"*) continue;; esac
  if [ -n "$want" ] && ! echo " $want " | grep -q " $n "; then continue; fi
  sed -e "s/^player_pos_x = .*/player_pos_x = $x/" -e "s/^player_pos_y = .*/player_pos_y = $y/" \
      -e "s/^player_pos_z = .*/player_pos_z = $z/" -e "s/^player_yaw = .*/player_yaw = $yaw/" \
      -e "s/^player_pitch = .*/player_pitch = $pitch/" -e "s/^time_of_day = .*/time_of_day = 15/" \
      -e "s/^day_night_enabled = .*/day_night_enabled = 0/" -e "s/^weapons_enabled = .*/weapons_enabled = 0/" \
      build/trshot/jam2.cfg > build/trshot/splash_$n.cfg
  for kv in $(echo "$more" | tr ';' ' '); do case "$kv" in cfg:*=*) k=${kv#cfg:}; k=${k%%=*}; v=${kv#*=}
      if grep -q "^$k = " build/trshot/splash_$n.cfg; then sed -i "s/^$k = .*/$k = $v/" build/trshot/splash_$n.cfg; else echo "$k = $v" >> build/trshot/splash_$n.cfg; fi ;; esac; done
  out=build/trshot/splashclip/$n
  rm -rf $out; mkdir -p $out
  set --
  [ "$hold" = 1 ] && set -- VIBE_TEST_HOLD=1
  [ "$more" != "-" ] && set -- "$@" $(echo "$more" | tr ';' ' ' | xargs -n1 | grep -v '^cfg:')
  body=VIBE_SHOT_NO_BODY=1; case "$more" in *TPS*) body=VIBE_SHOT_BODY=1;; esac      # (third person: the soldier is the picture)
  until mkdir "$R" 2>/dev/null; do
    if [ -n "$(find "$R" -maxdepth 0 -mmin +12 2>/dev/null)" ]; then rmdir "$R" 2>/dev/null; continue; fi
    ping -n 6 127.0.0.1 > /dev/null
  done
  while [ -d $BL ]; do ping -n 6 127.0.0.1 > /dev/null; done
  touch "$R"
  # (a copy of the game that falls over at once - somebody else's half-built change - is tried again a little later)
  for try in 1 2 3 4 5 6; do
    env VIBE_CFG=build/trshot/splash_$n.cfg VIBE_NO_NET=1 VIBE_TEST_SIZE=1280x720 VIBE_SHOT_NO_HUD=1 $body "$@" \
        $B/vibe.exe --frames $((after + 400)) --screenshot $out/f --screenshot-after $after --screenshot-burst 288 \
        --log build/trshot/splash_$n.log > /dev/null 2>&1 < /dev/null
    [ "$(ls $out | wc -l)" -ge 288 ] && break
    rmdir "$R" 2>/dev/null; ping -n 90 127.0.0.1 > /dev/null
    until mkdir "$R" 2>/dev/null; do ping -n 6 127.0.0.1 > /dev/null; done
    while [ -d $BL ]; do ping -n 6 127.0.0.1 > /dev/null; done
  done
  rmdir "$R" 2>/dev/null
  echo "$n: $(ls $out | wc -l) frames"
done
