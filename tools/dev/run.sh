#!/bin/bash
# run.sh <name> <frames> [extra env as VAR=val ...]  - a test shot with cfg build/trshot/<name>.cfg
# ONE test copy of the game at a time for everybody who shares this tree (the owner's rule):
#  - takes build/trshot/.runlock (others queue), stale after 12 minutes
#  - waits while somebody builds the exe it runs (build/trshot/.buildlock, or .buildlock_<agent>) so the
#    exe is never held during a link
# BUILD=<agent> among the extras: the exe of your own build folder, build_<agent>\vibe.exe (made by
# `bld.sh <agent>`), with the shaders built next to it. Without it: build\vibe.exe, as always.
# VIBE_HOT=1 among the extras: shader hot reload for this run (engine/shader_hot.h).
# The window is SHOWN (the owner watches test runs) and whoever sits at the PC may close it with its X: the run then
# ends early, the log says "[window] CLOSED FROM OUTSIDE" and it is not tried again (exit 3). VIBE_TEST_HIDE=1 among
# the extras: no window on the desktop; VIBE_TEST_NO_CLOSE=1: the X is ignored (a measuring run).
cd "$(dirname "$0")/../.." || exit 1          # (the project root; the old path build/trshot/run.sh forwards here)
mkdir -p build/trshot                           # (the work folder: locks, cfgs, pictures, logs - not tracked)
n=$1; fr=$2; shift; shift
dir=build; BL=build/trshot/.buildlock; exe=""
for a in "$@"; do case "$a" in EXE=*) exe=${a#EXE=} ;; BUILD=*) b=${a#BUILD=}; [ -n "$b" ] && { dir="build_$b"; BL="build/trshot/.buildlock_$b"; } ;; esac; done
[ -n "$exe" ] || exe=$dir/vibe.exe
[ -x "$exe" ] || { echo "NO EXE: $exe (bld.sh ${dir#build_} first)"; exit 1; }
R=build/trshot/.runlock
until mkdir "$R" 2>/dev/null; do
  if [ -n "$(find "$R" -maxdepth 0 -mmin +12 2>/dev/null)" ]; then rmdir "$R" 2>/dev/null; continue; fi
  ping -n 6 127.0.0.1 > /dev/null
done
trap 'rmdir "$R" 2>/dev/null' EXIT
rm -f build/trshot/$n.png
for i in 1 2 3 4; do
  while [ -d "$BL" ]; do ping -n 6 127.0.0.1 > /dev/null; done
  touch -c "$R"      # (-c: never make a FILE called .runlock when the folder is gone - mkdir could then never take it)
  env "$@" VIBE_CFG=build/trshot/$n.cfg VIBE_NO_NET=1 VIBE_TEST_SIZE=1280x720 VIBE_TEST_HOLD=1 $exe --frames $fr --screenshot build/trshot/$n.png --screenshot-after $((fr-100)) --log build/trshot/$n.log > /dev/null 2>&1
  [ -f build/trshot/$n.png ] && exit 0
  # (a run whose window was closed from outside - its X, somebody at the PC - is not started again: window.cpp says so in the log)
  if grep -aq "CLOSED FROM OUTSIDE.*the run ends here" build/trshot/$n.log 2>/dev/null; then echo "CLOSED FROM OUTSIDE (the window's X or a program asking it to close - see [window] in build/trshot/$n.log): not started again"; exit 3; fi
  ping -n 10 127.0.0.1 > /dev/null
done
echo "NO PICTURE"
