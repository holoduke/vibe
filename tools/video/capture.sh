#!/bin/bash
# The trailer's shots (docs/video/trailer.mp4): each a run of the game through the run lock (one game copy at
# a time, as build/trshot/run.sh), N consecutive frames of 1920 x 1080 at the fixed 60 Hz step of a --frames run,
# encoded at once to build/trshot/video/clips/<name>.mp4 (the frames are deleted after).
#   bash tools/video/capture.sh [name ...]          (no name: every shot of tools/video/shots.txt)
# VIDEO_BUILD=<name>: the exe of build_<name> (default: build\vibe.exe). The cut: tools/video/edit.sh.
# REAL TIME: a frame of the burst takes ~0.4 s to write, and the game's clock for water, wind, clouds and lamps is the
#   wall clock - so VIBE_SHOT_CLOCK=1 is always set here: that clock then goes a 60th of a second a frame like the
#   simulation, and the clip played at 60 fps shows everything at the game's own speed (v1 ran them ~24 x too fast).
# VIDEO_SIZE=640x360: a quick look at a take before the full one. VIDEO_LOCKS=<dir>: where the run lock is
#   (from another worktree: the shared tree's build/trshot - one game copy at a time on the machine).
# "BODY=1" among a shot's extras: the player's arms and weapon are drawn (first-person action).
# "HUD=1": the game's HUD stays in the picture (the aircraft's head-up display).
# shots.txt: name x y z yaw pitch first-frame frames hold more   (as tools/splash/capture.sh: yaw, pitch in
#   radians, forward = (sin yaw, ., -cos yaw); hold 1: the held camera (VIBE_TEST_HOLD); more: VAR=val;...
#   or - (a ";" inside one value is written "|"); cfg:<key>=<value> sets a line of the settings file; the time of day is 15 h unless a cfg: says else)
cd "$(dirname "$0")/../.." || exit 1
export PATH="$PATH:$LOCALAPPDATA/Microsoft/WinGet/Links"
want="$*"
R=${VIDEO_LOCKS:-build/trshot}/.runlock
B=${VIDEO_BUILD:+build_$VIDEO_BUILD}; B=${B:-build}; EXE=${VIDEO_EXE:-$B/vibe.exe}      # (VIDEO_EXE: an exe of another worktree, run from here)
BL=build/trshot/.buildlock${VIDEO_BUILD:+_$VIDEO_BUILD}
W=build/trshot/video
mkdir -p $W/clips $W/raw $W/look
grep -v '^#' ${SHOTS:-tools/video/shots.txt} | while read n x y z yaw pitch after frames hold more; do
  [ -z "$n" ] && continue
  if [ -n "$want" ] && ! echo " $want " | grep -q " $n "; then continue; fi
  cfg=$W/v_$n.cfg
  sed -e "s/^player_pos_x = .*/player_pos_x = $x/" -e "s/^player_pos_y = .*/player_pos_y = $y/" \
      -e "s/^player_pos_z = .*/player_pos_z = $z/" -e "s/^player_yaw = .*/player_yaw = $yaw/" \
      -e "s/^player_pitch = .*/player_pitch = $pitch/" -e "s/^time_of_day = .*/time_of_day = 15/" \
      -e "s/^day_night_enabled = .*/day_night_enabled = 0/" -e "s/^weapons_enabled = .*/weapons_enabled = 0/" \
      build/trshot/jam2.cfg > $cfg
  for kv in $(echo "$more" | tr ';' ' '); do case "$kv" in cfg:*=*) k=${kv#cfg:}; k=${k%%=*}; v=${kv#*=}
      if grep -q "^$k = " $cfg; then sed -i "s/^$k = .*/$k = $v/" $cfg; else echo "$k = $v" >> $cfg; fi ;; esac; done
  out=$W/raw/$n
  rm -rf $out; mkdir -p $out
  set --
  [ "$hold" = 1 ] && set -- VIBE_TEST_HOLD=1
  [ "$more" != "-" ] && set -- "$@" $(echo "$more" | tr ';' ' ' | xargs -n1 | grep -v '^cfg:' | tr '|' ';')
  hud=VIBE_SHOT_NO_HUD=1; case "$more" in *HUD=1*) hud=VIBE_SHOT_HUD=1;; esac
  body=VIBE_SHOT_NO_BODY=1; case "$more" in *TPS*|*BODY=1*) body=VIBE_SHOT_BODY=1;; esac
  until mkdir "$R" 2>/dev/null; do
    if [ -n "$(find "$R" -maxdepth 0 -mmin +12 2>/dev/null)" ]; then rmdir "$R" 2>/dev/null; continue; fi
    ping -n 2 127.0.0.1 > /dev/null
  done
  while [ -d $BL ]; do ping -n 6 127.0.0.1 > /dev/null; done
  for try in 1 2 3; do
    touch -c "$R"
    env VIBE_CFG=$cfg VIBE_NO_NET=1 VIBE_TEST_SIZE=${VIDEO_SIZE:-1920x1080} VIBE_SHOT_CLOCK=1 $hud $body "$@" \
        $EXE --frames $((after + frames + 60)) --screenshot $out/f --screenshot-after $after --screenshot-burst $frames \
        --log $W/v_$n.log > /dev/null 2>&1 < /dev/null
    [ "$(ls $out | wc -l)" -ge "$frames" ] && break
    rmdir "$R" 2>/dev/null; ping -n 60 127.0.0.1 > /dev/null
    until mkdir "$R" 2>/dev/null; do ping -n 6 127.0.0.1 > /dev/null; done
  done
  rmdir "$R" 2>/dev/null
  got=$(ls $out | wc -l)
  if [ "$got" -gt 0 ]; then
    ffmpeg -nostdin -hide_banner -loglevel error -y -framerate 60 -i $out/f.%02d.ppm -c:v libx264 -preset slow -crf 12 -pix_fmt yuv420p $W/clips/$n.mp4
    # a sheet of 12 pictures across the shot, to look at
    ffmpeg -nostdin -hide_banner -loglevel error -y -i $W/clips/$n.mp4 -vf "select='not(mod(n\,$(( (got + 11) / 12 ))))',scale=480:-1,tile=4x3" -frames:v 1 -update 1 $W/look/$n.jpg
  fi
  rm -rf $out
  echo "$n: $got frames"
done
