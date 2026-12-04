#!/bin/bash
# views.sh <tag> "<views>" [VAR=val ...] : the renderer's fixed views (2026-12-04), 1280x720 rendered 1:1.
#
#   BUILD=<name> tools/perf/views.sh after "station forest shore tank hwn burn"
#   BUILD=<name> tools/perf/views.sh before "forest" VIBE_GI_OPT=111        # one switch off: an A/B
#
# Per view: the last `gpu-passes` line and the last `[cpuprof]` line into build/trshot/views_<tag>.txt, the
# picture build/trshot/views_<view>_<tag>.png, the log beside it. Goes through build/trshot/run.sh (one game
# copy at a time; BUILD=<name> = the exe of build_<name>, default the shared build). The count of game
# copies seen before each run is written too: a number taken with another copy up is not a number.
#
# Views (x y z yaw pitch hour):
#   station  the service station's forecourt by day      forest  in the wood at home
#   shore    a street of Shoreside, the sea behind        tank    the launch site's tank farm
#   hwn      the coast highway at night, under its lamps  field   an open field at night, lamps far off
#   gb       the tank farm's apron from close by (the ground's bounce light)
#   sea      the open sea and a beach from the coast road
#   burn     a standing burnout on the runway road, the view going round the car: NOT held, 1500 frames
#            (25 s of game time: a frame is 1/60 s in a test run), the smoke passes read from the 14th
#            gpu-passes line (about 8 s in), the picture at frame 700.
#   SWEEP=120 BUILD=<name> tools/perf/views.sh sw "forest hwn" [VIBE_PROF_SWEEP_ONLY=terrain]
#       VIBE_PROF_SWEEP in those views (gfx_quality.cpp: one thing off or down per step, 120 frames each), ONE run
#       a view, printed as a table by tools/perf/sweep_table.pl (each step's sum, its difference from "base").
# A terrain shader edit: run one view with FR=9500 first (the driver compiles for a minute and a half).
cd "$(dirname "$0")/../.." || exit 1
tag=$1; views=$2; shift; shift
B=${BUILD:-}
exe=build/vibe.exe; [ -n "$B" ] && exe=build_$B/vibe.exe
out=build/trshot/views_$tag.txt
pose() { case $1 in
  station) echo "1640 42.0 548 -1.45 -0.03 14" ;;
  forest)  echo "139.4 30 -3.2 0 -0.05 14" ;;
  shore)   echo "2112 52 2715 -1.5708 -0.05 14" ;;
  tank)    echo "1425 38 860 2.43 -0.05 14" ;;
  hwn)     echo "1648 44 640 0.3 -0.05 23.5" ;;
  field)   echo "1545.3 37.2 540 3.1416 0.0 23.5" ;;
  gb)      echo "1436.1 38 872.9 2.43 -0.35 14" ;;
  sea)     echo "1700 44 640 1.5708 -0.1 14" ;;
  burn)    echo "1689.5 40 845 3.14159 -0.1 8" ;;
esac; }
take_lock() {
    R=build/trshot/.runlock
    until mkdir "$R" 2>/dev/null; do
      if [ -n "$(find "$R" -maxdepth 0 -mmin +12 2>/dev/null)" ]; then rmdir "$R" 2>/dev/null; continue; fi
      ping -n 6 127.0.0.1 > /dev/null
    done
    while [ -d build/trshot/.buildlock${B:+_$B} ]; do ping -n 6 127.0.0.1 > /dev/null; done
}
for v in $views; do
  n=views_${v}_$tag
  set -- $(pose $v) "$@"; x=$1; y=$2; z=$3; yaw=$4; pitch=$5; tod=$6; shift 6
  sed -e "s/^player_pos_x = .*/player_pos_x = $x/" -e "s/^player_pos_y = .*/player_pos_y = $y/" -e "s/^player_pos_z = .*/player_pos_z = $z/" \
      -e "s/^player_yaw = .*/player_yaw = $yaw/" -e "s/^player_pitch = .*/player_pitch = $pitch/" -e "s/^time_of_day = .*/time_of_day = $tod/" \
      -e "s/^render_scale = .*/render_scale = 1/" build/trshot/jam2.cfg > build/trshot/$n.cfg
  c0=$(tasklist | grep -ci '^vibe')
  if [ $v = burn ]; then
    take_lock
    rm -f build/trshot/$n.png
    env VIBE_TEST_JEEP=0,0 VIBE_TEST_JEEP_AT=1689.5,837.2,3.14159 VIBE_NO_NPC=1 VIBE_SHOT_NO_HUD=1 VIBE_TEST_BURNOUT=1,14 VIBE_TEST_JEEP_ORBIT=0.9,0.12,5.5 VIBE_PROF_ALWAYS=1 "$@" \
      VIBE_CFG=build/trshot/$n.cfg VIBE_NO_NET=1 VIBE_TEST_SIZE=1280x720 $exe --frames 1500 --screenshot build/trshot/$n.png --screenshot-after 700 --log build/trshot/$n.log > /dev/null 2>&1
    rmdir "$R" 2>/dev/null
    g=$(grep gpu-passes build/trshot/$n.log | sed -n "14p")
  elif [ -n "${SWEEP:-}" ]; then
    # (a sweep ends the run itself, before any picture: started once, here - run.sh would start it four times)
    take_lock
    env VIBE_TEST_GROUND=1 VIBE_SHOT_NO_HUD=1 VIBE_PROF_SWEEP=$SWEEP "$@" VIBE_CFG=build/trshot/$n.cfg VIBE_NO_NET=1 VIBE_TEST_SIZE=1280x720 VIBE_TEST_HOLD=1 \
      $exe --frames 40000 --log build/trshot/$n.log > /dev/null 2>&1
    rmdir "$R" 2>/dev/null
    echo "== $v (game copies before: $c0)"; perl tools/perf/sweep_table.pl build/trshot/$n.log
    rm -f build/trshot/$n.cfg
    continue
  else
    bash build/trshot/run.sh $n ${FR:-2500} ${B:+BUILD=$B} VIBE_TEST_GROUND=1 VIBE_SHOT_NO_HUD=1 "$@"
    g=$(grep gpu-passes build/trshot/$n.log | tail -1)
  fi
  echo "$v copies=$c0 $(echo "$g" | sed 's/.*gpu-passes //')" >> $out
  echo "$v cpu $(grep '\[cpuprof\]' build/trshot/$n.log | tail -1 | sed 's/.*ms\/frame: //')" >> $out
  rm -f build/trshot/$n.cfg
done
grep -v " cpu " $out
